// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_SPACES_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_SPACES_HANDLER_H_

#include "base/values.h"
#include "base/memory/weak_ptr.h"
#include "components/prefs/pref_change_registrar.h"
#include "content/public/browser/web_ui_message_handler.h"

class BrowserWindowInterface;
class Profile;

namespace mast {

// chrome://mast/spaces (resources/spaces.html): the page where workspaces and
// containers are made, named, coloured, reordered and deleted, and where the
// settings of stacks and split view are. Every message ends by sending the
// page the whole state again ("mastSpaces"), and so does a change made
// somewhere else (a menu, a shortcut) while the page is open.
class MastSpacesHandler : public content::WebUIMessageHandler {
 public:
  MastSpacesHandler();
  MastSpacesHandler(const MastSpacesHandler&) = delete;
  MastSpacesHandler& operator=(const MastSpacesHandler&) = delete;
  ~MastSpacesHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

 private:
  using Handler = void (MastSpacesHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  Profile* profile();
  // The window the page is in.
  BrowserWindowInterface* browser();

  void Send();

  void HandleGet(const base::ListValue& args);
  void HandleWorkspaceNew(const base::ListValue& args);
  void HandleWorkspaceEdit(const base::ListValue& args);
  void HandleWorkspaceMove(const base::ListValue& args);
  void HandleWorkspaceSwitch(const base::ListValue& args);
  void HandleWorkspaceDelete(const base::ListValue& args);
  void HandleWorkspaceUndo(const base::ListValue& args);
  void HandleWorkspaceKeys(const base::ListValue& args);
  void HandleContainerNew(const base::ListValue& args);
  void HandleContainerEdit(const base::ListValue& args);
  void HandleContainerMove(const base::ListValue& args);
  void HandleContainerDelete(const base::ListValue& args);
  void HandleContainerOpen(const base::ListValue& args);
  void HandleContainerKeeps(const base::ListValue& args);
  void HandleContainerSites(const base::ListValue& args);
  void HandleContainerClear(const base::ListValue& args);
  void HandleContainerOpenSite(const base::ListValue& args);
  // mastContainerSites(id, sites): where the container holds cookies.
  void SendSites(const std::string& id, std::vector<std::string> sites);
  void AfterClear(const std::string& id,
                  const std::string& what,
                  const std::string& site);
  void HandleTabShow(const base::ListValue& args);
  void HandleStacksAccordion(const base::ListValue& args);
  void HandleSplitKeys(const base::ListValue& args);
  void HandleDragToArrange(const base::ListValue& args);
  void HandleSleepMinutes(const base::ListValue& args);
  void HandleSleepRestored(const base::ListValue& args);
  void HandleSleepOthers(const base::ListValue& args);
  void HandleSleepMaxAwake(const base::ListValue& args);
  void HandleTile(const base::ListValue& args);
  void HandleAwayPut(const base::ListValue& args);
  void HandleAwayOpen(const base::ListValue& args);
  void HandleAwayForget(const base::ListValue& args);
  void HandleAwayCopies(const base::ListValue& args);
  void HandleAwayCopy(const base::ListValue& args);

  PrefChangeRegistrar prefs_;
  base::WeakPtrFactory<MastSpacesHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_SPACES_HANDLER_H_
