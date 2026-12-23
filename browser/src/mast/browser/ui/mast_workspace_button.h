// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_WORKSPACE_BUTTON_H_
#define MAST_BROWSER_UI_MAST_WORKSPACE_BUTTON_H_

#include <memory>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "ui/base/metadata/metadata_header_macros.h"

class BrowserWindowInterface;

namespace ui {
class MouseWheelEvent;
class SimpleMenuModel;
}  // namespace ui

namespace views {
class MenuRunner;
}  // namespace views

namespace mast {

// The toolbar's workspace button: a dot in the colour of the workspace this
// window is, and on a click the list of workspaces to switch to
// (mast_workspaces.h, WorkspaceSwitcherMenu). A window that isn't a
// workspace's shows a ring instead. Turning the mouse wheel over it goes to
// the next or the previous workspace. Hidden while there are no workspaces,
// so the toolbar is unchanged for anyone who doesn't use them.
class MastWorkspaceButton : public ToolbarButton {
  METADATA_HEADER(MastWorkspaceButton, ToolbarButton)

 public:
  explicit MastWorkspaceButton(BrowserWindowInterface* browser);
  MastWorkspaceButton(const MastWorkspaceButton&) = delete;
  MastWorkspaceButton& operator=(const MastWorkspaceButton&) = delete;
  ~MastWorkspaceButton() override;

  // ToolbarButton:
  void UpdateIcon() override;
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override;

 private:
  // The list, the workspace in front or this window's workspace changed.
  void Refresh();
  void ShowMenu();
  // To the next (1) or the previous (-1) workspace.
  void Step(int step);

  const raw_ptr<BrowserWindowInterface> browser_;
  base::CallbackListSubscription changed_;
  // The open menu. The model outlives the runner that shows it.
  std::unique_ptr<ui::SimpleMenuModel> menu_model_;
  std::unique_ptr<views::MenuRunner> menu_runner_;
  base::WeakPtrFactory<MastWorkspaceButton> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_WORKSPACE_BUTTON_H_
