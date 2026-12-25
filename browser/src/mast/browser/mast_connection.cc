// Copyright 2026 The Mast Authors

#include "mast/browser/mast_connection.h"

#include <algorithm>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "chrome/browser/browser_process.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/network_service_instance.h"
#include "mast/browser/mast_blocks.h"
#include "mast/browser/mast_prefs.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/base/url_util.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom.h"

namespace mast {

namespace {

// A link that is gone for less than this was never gone (Wi-Fi changing
// access points, a laptop waking up).
constexpr base::TimeDelta kLinkSettles = base::Milliseconds(1500);
// The site isn't asked more often than this.
constexpr base::TimeDelta kAskAtMost = base::Seconds(5);
// How long it gets to answer.
constexpr base::TimeDelta kAnswerWithin = base::Seconds(6);
// While the connection is gone it is asked again after 5 s, 10 s, 20 s, then
// every 30 s.
constexpr base::TimeDelta kAskAgain = base::Seconds(5);
constexpr base::TimeDelta kAskAgainMost = base::Seconds(30);
// Preview: how long "gone" shows before "back".
constexpr base::TimeDelta kPreviewGone = base::Milliseconds(2600);

constexpr net::NetworkTrafficAnnotationTag kAnnotation =
    net::DefineNetworkTrafficAnnotation("mast_connection_check", R"(
      semantics {
        sender: "Connection ring"
        description:
          "When a page fails to load because nothing answered, the browser "
          "asks the last site that did answer for its headers, to tell a "
          "connection that is gone from a site that is down. While the "
          "connection is gone it asks again every few seconds."
        trigger: "A page failing to load for a network reason."
        data: "None: a HEAD request for the site's front page, no cookies."
        destination: WEBSITE
      }
      policy {
        cookies_allowed: NO
        setting: "Switching the connection ring off stops these requests."
        policy_exception_justification: "Not implemented."
      })");

bool RingOn() {
  PrefService* local =
      g_browser_process ? g_browser_process->local_state() : nullptr;
  return !local || !local->FindPreference(kConnectionRingPref) ||
         local->GetBoolean(kConnectionRingPref);
}

// The reasons a page fails when the internet, not the site, is the trouble.
bool NothingAnswered(int net_error) {
  switch (net_error) {
    case net::ERR_INTERNET_DISCONNECTED:
    case net::ERR_NAME_NOT_RESOLVED:
    case net::ERR_NAME_RESOLUTION_FAILED:
    case net::ERR_DNS_TIMED_OUT:
    case net::ERR_ADDRESS_UNREACHABLE:
    case net::ERR_NETWORK_CHANGED:
    case net::ERR_CONNECTION_TIMED_OUT:
    case net::ERR_TIMED_OUT:
    case net::ERR_PROXY_CONNECTION_FAILED:
      return true;
    default:
      return false;
  }
}

// A site on the internet: not this computer, not an address, not a name of
// the local network (those answer without any internet).
bool Public(const GURL& url) {
  return url.SchemeIsHTTPOrHTTPS() && !url.HostIsIPAddress() &&
         !net::IsLocalhost(url) && url.host().find('.') != std::string::npos;
}

}  // namespace

// static
MastConnection& MastConnection::Get() {
  static base::NoDestructor<MastConnection> connection;
  return *connection;
}

MastConnection::MastConnection() = default;
MastConnection::~MastConnection() = default;

void MastConnection::Start() {
  if (started_) {
    return;
  }
  started_ = true;
  network::NetworkConnectionTracker* tracker =
      content::GetNetworkConnectionTracker();
  if (!tracker) {
    return;
  }
  tracker->AddLeakyNetworkConnectionObserver(this);
  net::NetworkChangeNotifier::ConnectionType type =
      net::NetworkChangeNotifier::CONNECTION_UNKNOWN;
  if (tracker->GetConnectionType(
          &type, base::BindOnce(&MastConnection::OnConnectionChanged,
                                base::Unretained(this)))) {
    OnConnectionChanged(type);
  }
}

void MastConnection::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void MastConnection::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

void MastConnection::OnConnectionChanged(
    net::NetworkChangeNotifier::ConnectionType type) {
  if (type == net::NetworkChangeNotifier::CONNECTION_NONE) {
    if (link_ && !link_timer_.IsRunning()) {
      link_timer_.Start(FROM_HERE, kLinkSettles,
                        base::BindOnce(&MastConnection::SetLink,
                                       base::Unretained(this), false));
    }
    return;
  }
  link_timer_.Stop();
  SetLink(true);
}

void MastConnection::SetLink(bool up) {
  if (link_ == up) {
    return;
  }
  const bool was = online();
  link_ = up;
  if (up && !reach_) {
    // A network again: is the internet behind it?
    misses_ = 0;
    asked_ = base::TimeTicks();
    ask_timer_.Stop();
    Ask();
  }
  Tell(was);
}

void MastConnection::SetReach(bool reach) {
  if (reach_ == reach) {
    return;
  }
  const bool was = online();
  reach_ = reach;
  Tell(was);
}

void MastConnection::Tell(bool was_online) {
  const bool now = online();
  if (now == was_online) {
    return;
  }
  for (Observer& observer : observers_) {
    observer.OnConnectionChanged(now);
  }
}

void MastConnection::PageFailed(int net_error) {
  if (NothingAnswered(net_error) && link_ && reach_) {
    Ask();
  }
}

void MastConnection::PageAnswered(const GURL& url, bool private_window) {
  if (!Public(url)) {
    return;
  }
  if (!private_window) {
    last_good_ = url.GetWithEmptyPath();
  }
  misses_ = 0;
  ask_timer_.Stop();
  SetReach(true);
}

void MastConnection::Ask() {
  if (loader_ || !link_ || !RingOn() || !last_good_.is_valid() ||
      !g_browser_process || !g_browser_process->shared_url_loader_factory()) {
    return;
  }
  // A site blocked since it answered is left alone, like everywhere else.
  if (MastBlocks::Get().IsBlocked(last_good_)) {
    last_good_ = GURL();
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  if (!asked_.is_null() && now - asked_ < kAskAtMost) {
    return;
  }
  asked_ = now;
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = last_good_;
  request->method = "HEAD";
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_BYPASS_CACHE | net::LOAD_DISABLE_CACHE;
  loader_ = network::SimpleURLLoader::Create(std::move(request), kAnnotation);
  loader_->SetAllowHttpErrorResults(true);
  loader_->SetTimeoutDuration(kAnswerWithin);
  loader_->DownloadHeadersOnly(
      g_browser_process->shared_url_loader_factory().get(),
      base::BindOnce(&MastConnection::OnAnswer, base::Unretained(this)));
}

void MastConnection::OnAnswer(scoped_refptr<net::HttpResponseHeaders> headers) {
  // Any answer counts, a refusal too: something out there was reached.
  const bool answered = headers || !NothingAnswered(loader_->NetError());
  loader_.reset();
  if (answered) {
    misses_ = 0;
    ask_timer_.Stop();
    SetReach(true);
    return;
  }
  ++misses_;
  SetReach(false);
  if (!link_) {
    return;  // the system says when there is a network again
  }
  const base::TimeDelta wait =
      std::min(kAskAgain * (1 << std::min(misses_ - 1, 3)), kAskAgainMost);
  ask_timer_.Start(FROM_HERE, wait,
                   base::BindOnce(&MastConnection::Ask, base::Unretained(this)));
}

void MastConnection::Preview() {
  if (!online() || preview_timer_.IsRunning()) {
    return;
  }
  for (Observer& observer : observers_) {
    observer.OnConnectionChanged(false);
  }
  preview_timer_.Start(FROM_HERE, kPreviewGone,
                       base::BindOnce(
                           [](MastConnection* self) {
                             if (!self->online()) {
                               return;  // it went for real meanwhile
                             }
                             for (Observer& observer : self->observers_) {
                               observer.OnConnectionChanged(true);
                             }
                           },
                           base::Unretained(this)));
}

}  // namespace mast
