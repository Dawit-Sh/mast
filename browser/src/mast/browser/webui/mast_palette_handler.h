// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_PALETTE_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_PALETTE_HANDLER_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/values.h"
#include "components/history/core/browser/history_types.h"
#include "content/public/browser/web_ui_message_handler.h"

class BrowserWindowInterface;

namespace mast {

// The command palette's page (resources/palette.html; the window that shows
// it is mast/browser/ui/mast_command_palette.h).
//
// "paletteGet" answers with everything that can be listed without waiting
// ("mastPalette"): the open tabs of every window and workspace of the
// profile, the workspaces, what was closed lately, and the commands that can
// run now. "paletteSearch" adds what has to be looked up (bookmarks and
// history) and answers later ("mastPaletteFound", with the number it was
// asked with, so a late answer to an old question is dropped by the page).
// "paletteRun" does one row and closes the palette, unless the row stays
// useful (closing or sleeping a tab from the list).
//
// "paletteShow" opens the palette from any of the browser's own pages (the
// new tab page has a button for it).
class MastPaletteHandler : public content::WebUIMessageHandler {
 public:
  MastPaletteHandler();
  MastPaletteHandler(const MastPaletteHandler&) = delete;
  MastPaletteHandler& operator=(const MastPaletteHandler&) = delete;
  ~MastPaletteHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptDisallowed() override;

 private:
  using Handler = void (MastPaletteHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  // The window this page works for: the palette's, or the tab's.
  BrowserWindowInterface* Window();
  void Send();

  void HandleShow(const base::ListValue& args);
  void HandleGet(const base::ListValue& args);
  void HandleRun(const base::ListValue& args);
  void HandleSearch(const base::ListValue& args);
  void HandleClose(const base::ListValue& args);

  void OnHistory(int asked,
                 base::ListValue bookmarks,
                 history::QueryResults results);

  base::CancelableTaskTracker tracker_;
  base::WeakPtrFactory<MastPaletteHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_PALETTE_HANDLER_H_
