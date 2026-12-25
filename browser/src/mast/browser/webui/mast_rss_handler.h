// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_RSS_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_RSS_HANDLER_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "mast/browser/webui/mast_rss.h"

class BrowserWindowInterface;

namespace mast {

// The Feeds page (chrome://<host>/feeds): the sites followed by RSS or Atom
// and what they published, from the profile's RssStore.
//
// Messages from the page:
//   feedsGet                    -> mastFeeds(state), and again on a change
//   feedsAdd [address]          -> mastFeedAdded({id, error})
//   feedsImport [opml text]     -> mastFeedsImported(count, or -1)
//   feedsRemove [feed id]
//   feedsRename [feed id, name]
//   feedsCheck [feed id or ""]  asks the sites now
//   feedsRead [[item keys], read]
//   feedsReadAll [feed id or ""]
//   feedsOpen [item key]        opens it in a new tab and marks it read
//   feedsLater [item key]       -> mastFeedLater(key, ok): on the reading list
//
// While a Feeds page is open the feeds are asked again every quarter of an
// hour; with none open, nothing is asked.
class MastRssHandler : public content::WebUIMessageHandler,
                       public RssStore::Observer {
 public:
  MastRssHandler();
  MastRssHandler(const MastRssHandler&) = delete;
  MastRssHandler& operator=(const MastRssHandler&) = delete;
  ~MastRssHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

  // RssStore::Observer:
  void OnFeedsChanged() override;

 private:
  using Handler = void (MastRssHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  RssStore* store();
  BrowserWindowInterface* window();
  void Send();

  void HandleGet(const base::ListValue& args);
  void HandleAdd(const base::ListValue& args);
  void HandleImport(const base::ListValue& args);
  void HandleRemove(const base::ListValue& args);
  void HandleRename(const base::ListValue& args);
  void HandleCheck(const base::ListValue& args);
  void HandleRead(const base::ListValue& args);
  void HandleReadAll(const base::ListValue& args);
  void HandleOpen(const base::ListValue& args);
  void HandleLater(const base::ListValue& args);

  void OnAdded(const std::string& id, const std::string& error);
  void OnImported(int count);

  base::ScopedObservation<RssStore, RssStore::Observer> observation_{this};
  // Changes that come close together are sent as one.
  base::OneShotTimer send_timer_;
  base::RepeatingTimer check_timer_;
  base::WeakPtrFactory<MastRssHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_RSS_HANDLER_H_
