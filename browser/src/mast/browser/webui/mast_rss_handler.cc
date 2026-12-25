// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_rss_handler.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/string_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_reading.h"
#include "url/gurl.h"

namespace mast {

namespace {

// The most the page may send at once.
constexpr size_t kLongestAddress = 2048;
constexpr size_t kLargestList = 2 * 1024 * 1024;
constexpr size_t kMostKeys = 5000;
// How often an open page asks the sites again (the store leaves alone a
// feed asked less than a quarter of an hour ago).
constexpr base::TimeDelta kCheckEvery = base::Minutes(15);

// What a person types as an address: "example.com/feed" is https.
GURL AddressOf(const std::string& typed) {
  std::string text(base::TrimWhitespaceASCII(typed, base::TRIM_ALL));
  if (text.empty() || text.size() > kLongestAddress) {
    return GURL();
  }
  if (text.find("://") == std::string::npos) {
    text = "https://" + text;
  }
  const GURL url(text);
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS() ? url : GURL();
}

const std::string* StringAt(const base::ListValue& args, size_t index) {
  return index < args.size() ? args[index].GetIfString() : nullptr;
}

}  // namespace

MastRssHandler::MastRssHandler() = default;

MastRssHandler::~MastRssHandler() = default;

void MastRssHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastRssHandler::RegisterMessages() {
  On("feedsGet", &MastRssHandler::HandleGet);
  On("feedsAdd", &MastRssHandler::HandleAdd);
  On("feedsImport", &MastRssHandler::HandleImport);
  On("feedsRemove", &MastRssHandler::HandleRemove);
  On("feedsRename", &MastRssHandler::HandleRename);
  On("feedsCheck", &MastRssHandler::HandleCheck);
  On("feedsRead", &MastRssHandler::HandleRead);
  On("feedsReadAll", &MastRssHandler::HandleReadAll);
  On("feedsOpen", &MastRssHandler::HandleOpen);
  On("feedsLater", &MastRssHandler::HandleLater);
}

void MastRssHandler::OnJavascriptAllowed() {
  if (RssStore* feeds = store()) {
    observation_.Observe(feeds);
    check_timer_.Start(
        FROM_HERE, kCheckEvery,
        base::BindRepeating(
            [](MastRssHandler* self) {
              if (RssStore* feeds = self->store()) {
                feeds->Check(std::string(), /*even_if_fresh=*/false);
              }
            },
            base::Unretained(this)));
  }
}

void MastRssHandler::OnJavascriptDisallowed() {
  observation_.Reset();
  send_timer_.Stop();
  check_timer_.Stop();
  weak_factory_.InvalidateWeakPtrs();
}

RssStore* MastRssHandler::store() {
  return RssStore::For(Profile::FromWebUI(web_ui()));
}

BrowserWindowInterface* MastRssHandler::window() {
  tabs::TabInterface* tab =
      tabs::TabInterface::MaybeGetFromContents(web_ui()->GetWebContents());
  return tab ? tab->GetBrowserWindowInterface() : nullptr;
}

void MastRssHandler::OnFeedsChanged() {
  if (!send_timer_.IsRunning()) {
    send_timer_.Start(
        FROM_HERE, base::Milliseconds(100),
        base::BindOnce(&MastRssHandler::Send, base::Unretained(this)));
  }
}

void MastRssHandler::Send() {
  if (!IsJavascriptAllowed()) {
    return;
  }
  RssStore* feeds = store();
  if (!feeds) {
    base::DictValue none;
    none.Set("none", true);
    CallJavascriptFunction("mastFeeds", none);
    return;
  }
  CallJavascriptFunction("mastFeeds", feeds->State());
}

void MastRssHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  Send();
  if (RssStore* feeds = store()) {
    feeds->Check(std::string(), /*even_if_fresh=*/false);
  }
}

void MastRssHandler::HandleAdd(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* address = StringAt(args, 0);
  const GURL url = address ? AddressOf(*address) : GURL();
  if (!feeds || !url.is_valid()) {
    OnAdded(std::string(), "That is not a web address.");
    return;
  }
  feeds->Add(url, base::BindOnce(&MastRssHandler::OnAdded,
                                 weak_factory_.GetWeakPtr()));
}

void MastRssHandler::OnAdded(const std::string& id, const std::string& error) {
  if (!IsJavascriptAllowed()) {
    return;
  }
  base::DictValue answer;
  answer.Set("id", id);
  answer.Set("error", error);
  CallJavascriptFunction("mastFeedAdded", answer);
}

void MastRssHandler::HandleImport(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* text = StringAt(args, 0);
  if (!feeds || !text || text->empty() || text->size() > kLargestList) {
    OnImported(-1);
    return;
  }
  feeds->Import(*text, base::BindOnce(&MastRssHandler::OnImported,
                                      weak_factory_.GetWeakPtr()));
}

void MastRssHandler::OnImported(int count) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastFeedsImported", base::Value(count));
  }
}

void MastRssHandler::HandleRemove(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* id = StringAt(args, 0);
  if (feeds && id) {
    feeds->Remove(*id);
  }
}

void MastRssHandler::HandleRename(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* id = StringAt(args, 0);
  const std::string* name = StringAt(args, 1);
  if (feeds && id && name && name->size() <= 1200) {
    feeds->Rename(*id, *name);
  }
}

void MastRssHandler::HandleCheck(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* id = StringAt(args, 0);
  if (feeds) {
    feeds->Check(id ? *id : std::string(), /*even_if_fresh=*/true);
  }
}

void MastRssHandler::HandleRead(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  if (!feeds || args.size() < 2 || !args[0].is_list() || !args[1].is_bool() ||
      args[0].GetList().size() > kMostKeys) {
    return;
  }
  std::vector<std::string> keys;
  for (const base::Value& key : args[0].GetList()) {
    if (key.is_string() && key.GetString().size() <= 32) {
      keys.push_back(key.GetString());
    }
  }
  feeds->MarkRead(keys, args[1].GetBool());
}

void MastRssHandler::HandleReadAll(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* id = StringAt(args, 0);
  if (feeds) {
    feeds->MarkAllRead(id ? *id : std::string());
  }
}

void MastRssHandler::HandleOpen(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* key = StringAt(args, 0);
  const RssItem* item = feeds && key ? feeds->Find(*key) : nullptr;
  BrowserWindowInterface* w = window();
  if (!item || !w) {
    return;
  }
  // The store keeps http and https links only. The tab is an ordinary one:
  // a blocked site shows the block page there as anywhere.
  const GURL url(item->link);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return;
  }
  const std::string opened = item->key;
  OpenTabInContainer(w, std::string(), url);
  feeds->MarkRead({opened}, true);
}

void MastRssHandler::HandleLater(const base::ListValue& args) {
  AllowJavascript();
  RssStore* feeds = store();
  const std::string* key = StringAt(args, 0);
  const RssItem* item = feeds && key ? feeds->Find(*key) : nullptr;
  if (!key) {
    return;
  }
  bool ok = false;
  if (item) {
    const GURL url(item->link);
    ok = url.is_valid() && url.SchemeIsHTTPOrHTTPS() &&
         AddToReadingList(Profile::FromWebUI(web_ui()), url, item->title);
  }
  CallJavascriptFunction("mastFeedLater", base::Value(*key), base::Value(ok));
}

}  // namespace mast
