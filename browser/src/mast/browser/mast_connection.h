// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_MAST_CONNECTION_H_
#define MAST_BROWSER_MAST_CONNECTION_H_

#include <memory>

#include "base/memory/scoped_refptr.h"
#include "base/no_destructor.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "net/base/network_change_notifier.h"
#include "services/network/public/cpp/network_connection_tracker.h"
#include "url/gurl.h"

namespace net {
class HttpResponseHeaders;
}

namespace network {
class SimpleURLLoader;
}

namespace mast {

// Whether the internet can be reached, as far as the browser can tell. One for
// the whole browser; the windows draw it (ui/mast_connection_ring.h).
//
// Two things are put together:
//   - The link: the system says there is no network at all (Wi-Fi off, cable
//     out, flight mode). A drop shorter than a moment is ignored.
//   - The reach: the link is up but nothing answers (the router is on and the
//     line behind it is down). The system doesn't notice that. Here it shows
//     when a page fails to load for a reason of that kind: the last site that
//     did answer is asked once whether it still does (a request for its
//     headers, without cookies). If it doesn't, the connection counts as gone,
//     and that site is asked again every so often until it answers or any
//     page loads. Nothing else is ever contacted, sites opened in a private
//     window are never the one asked, and a blocked site is never asked.
//
// With the ring switched off (kConnectionRingPref) nothing is asked.
class MastConnection
    : public network::NetworkConnectionTracker::NetworkConnectionObserver {
 public:
  class Observer : public base::CheckedObserver {
   public:
    // The connection went (false) or is back (true).
    virtual void OnConnectionChanged(bool online) = 0;
  };

  static MastConnection& Get();

  MastConnection(const MastConnection&) = delete;
  MastConnection& operator=(const MastConnection&) = delete;

  // Starts listening to the system. Again is free.
  void Start();

  bool online() const { return link_ && reach_; }

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // From MastNavigationThrottle, for a page in a tab (not its frames):
  // loading it failed with `net_error`, or its site answered.
  void PageFailed(int net_error);
  void PageAnswered(const GURL& url, bool private_window);

  // Shows what losing the connection and getting it back look like, without
  // either happening (the Health page's "Show me", and the tests).
  void Preview();

  // network::NetworkConnectionTracker::NetworkConnectionObserver:
  void OnConnectionChanged(
      net::NetworkChangeNotifier::ConnectionType type) override;

 private:
  friend class base::NoDestructor<MastConnection>;

  MastConnection();
  ~MastConnection() override;

  void SetLink(bool up);
  void SetReach(bool reach);
  void Tell(bool was_online);
  void Ask();
  void OnAnswer(scoped_refptr<net::HttpResponseHeaders> headers);

  bool started_ = false;
  bool link_ = true;
  bool reach_ = true;
  // The last public site that answered in a normal window.
  GURL last_good_;
  base::TimeTicks asked_;
  int misses_ = 0;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::OneShotTimer link_timer_;
  base::OneShotTimer ask_timer_;
  base::OneShotTimer preview_timer_;
  base::ObserverList<Observer> observers_;
};

}  // namespace mast

#endif  // MAST_BROWSER_MAST_CONNECTION_H_
