// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_DOWNLOADS_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_DOWNLOADS_HANDLER_H_

#include <memory>
#include <set>
#include <string>

#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "components/download/content/public/all_download_item_notifier.h"
#include "components/prefs/pref_change_registrar.h"
#include "content/public/browser/web_ui_message_handler.h"

class Profile;

namespace content {
class DownloadManager;
}  // namespace content

namespace download {
class DownloadItem;
}  // namespace download

namespace mast {

// chrome://mast/downloads (resources/downloads.html): every download with its
// parts, speed and what Mast is doing with it (mast/browser/ui/
// mast_downloads.h), and the download settings.
//
// "downloadsGet" answers with the whole list ("mastDownloads"). After that
// the page hears only what changed ("mastDownloadsChanged"), a few times a
// second at most, however fast the downloads report.
class MastDownloadsHandler : public content::WebUIMessageHandler,
                             public download::AllDownloadItemNotifier::Observer {
 public:
  MastDownloadsHandler();
  MastDownloadsHandler(const MastDownloadsHandler&) = delete;
  MastDownloadsHandler& operator=(const MastDownloadsHandler&) = delete;
  ~MastDownloadsHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

  // download::AllDownloadItemNotifier::Observer:
  void OnManagerInitialized(content::DownloadManager* manager) override;
  void OnDownloadCreated(content::DownloadManager* manager,
                         download::DownloadItem* item) override;
  void OnDownloadUpdated(content::DownloadManager* manager,
                         download::DownloadItem* item) override;
  void OnDownloadRemoved(content::DownloadManager* manager,
                         download::DownloadItem* item) override;

 private:
  using Handler = void (MastDownloadsHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  Profile* profile();
  content::DownloadManager* manager();
  // The download a message names (its first argument is the id).
  download::DownloadItem* Find(const base::ListValue& args);

  base::DictValue Settings();
  base::DictValue Item(download::DownloadItem* item);
  void SendAll();
  void SendSettings();
  // Tells the page about this download soon (with the others that changed).
  void Changed(const std::string& id);
  void SendChanged();
  // While a download waits for its next try the page counts the seconds
  // down; nothing else reports then, so the handler does.
  void SendWaiting();

  void HandleGet(const base::ListValue& args);
  void HandlePause(const base::ListValue& args);
  void HandleResume(const base::ListValue& args);
  void HandleCancel(const base::ListValue& args);
  void HandleKeep(const base::ListValue& args);
  void HandleRemove(const base::ListValue& args);
  void HandleOpen(const base::ListValue& args);
  void HandleShow(const base::ListValue& args);
  void HandleAgain(const base::ListValue& args);
  void HandleNew(const base::ListValue& args);
  void HandleClear(const base::ListValue& args);
  void HandleSet(const base::ListValue& args);
  void HandleHash(const base::ListValue& args);
  void HandleFolder(const base::ListValue& args);

  // Starts a download of `url` as if a link to it had been clicked.
  // An empty string, or why it didn't start.
  std::string Start(const std::string& url, const std::string& referrer);
  void GotHash(const std::string& id, const std::string& hash);

  std::unique_ptr<download::AllDownloadItemNotifier> notifier_;
  PrefChangeRegistrar local_prefs_;
  std::set<std::string> changed_;
  base::OneShotTimer send_timer_;
  base::RepeatingTimer waiting_timer_;
  base::WeakPtrFactory<MastDownloadsHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_DOWNLOADS_HANDLER_H_
