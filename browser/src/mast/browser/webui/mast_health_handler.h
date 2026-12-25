// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_HEALTH_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_HEALTH_HANDLER_H_

#include <cstdint>
#include <utility>

#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "mast/browser/mast_connection.h"

namespace mast {

// chrome://deck/health (resources/health.html): how the last time ended and
// whether the tabs came back, what has ended badly (mast/browser/ui/
// mast_health.h), the crash files on this computer, and the connection ring
// (mast/browser/ui/mast_connection_ring.h).
//
// "healthGet" answers with everything ("mastHealth"), and so does every
// change while the page is open.
class MastHealthHandler : public content::WebUIMessageHandler,
                          public MastConnection::Observer {
 public:
  MastHealthHandler();
  MastHealthHandler(const MastHealthHandler&) = delete;
  MastHealthHandler& operator=(const MastHealthHandler&) = delete;
  ~MastHealthHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

  // MastConnection::Observer:
  void OnConnectionChanged(bool online) override;

 private:
  using Handler = void (MastHealthHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  void Send();
  // Counts the crash files, then sends.
  void Count();
  void OnCounted(std::pair<int, int64_t> files);

  void HandleGet(const base::ListValue& args);
  void HandleClear(const base::ListValue& args);
  void HandleRing(const base::ListValue& args);
  void HandlePreview(const base::ListValue& args);
  void HandleFolder(const base::ListValue& args);
  void HandleDeleteFiles(const base::ListValue& args);

  int files_ = 0;
  int64_t file_bytes_ = 0;
  PrefChangeRegistrar local_prefs_;
  base::WeakPtrFactory<MastHealthHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_HEALTH_HANDLER_H_
