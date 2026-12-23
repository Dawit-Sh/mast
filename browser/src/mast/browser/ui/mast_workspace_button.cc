// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_workspace_button.h"

#include <optional>
#include <string>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/ui/mast_workspaces.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/canvas_image_source.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/menu/menu_types.h"

namespace mast {

namespace {

constexpr int kImageSize = 16;

// A filled dot (a workspace's colour), or a ring (no workspace).
class MarkSource : public gfx::CanvasImageSource {
 public:
  MarkSource(SkColor color, bool ring)
      : gfx::CanvasImageSource(gfx::Size(kImageSize, kImageSize)),
        color_(color),
        ring_(ring) {}

  // gfx::CanvasImageSource:
  void Draw(gfx::Canvas* canvas) override {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(color_);
    if (ring_) {
      flags.setStyle(cc::PaintFlags::kStroke_Style);
      flags.setStrokeWidth(1.5f);
    }
    canvas->DrawCircle(gfx::PointF(kImageSize / 2.f, kImageSize / 2.f),
                       ring_ ? 4.25f : 5.f, flags);
  }

 private:
  const SkColor color_;
  const bool ring_;
};

}  // namespace

MastWorkspaceButton::MastWorkspaceButton(BrowserWindowInterface* browser)
    : ToolbarButton(base::BindRepeating(&MastWorkspaceButton::ShowMenu,
                                        base::Unretained(this))),
      browser_(browser) {
  changed_ = AddWorkspacesChangedCallback(base::BindRepeating(
      &MastWorkspaceButton::Refresh, base::Unretained(this)));
  Refresh();
}

MastWorkspaceButton::~MastWorkspaceButton() = default;

void MastWorkspaceButton::UpdateIcon() {
  // The ring's grey comes from the theme, which a view has once it is in a
  // window (being put in one calls this again).
  if (!GetWidget()) {
    return;
  }
  Profile* profile = browser_->GetProfile();
  const std::optional<Workspace> here =
      FindWorkspace(profile, WorkspaceOf(browser_));
  const ui::ImageModel image = ui::ImageModel::FromImageSkia(
      gfx::CanvasImageSource::MakeImageSkia<MarkSource>(
          here ? ContainerSkColor(here->color)
               : GetForegroundColor(ButtonState::STATE_NORMAL),
          !here));
  for (ButtonState state : {ButtonState::STATE_NORMAL,
                            ButtonState::STATE_HOVERED,
                            ButtonState::STATE_PRESSED}) {
    SetImageModel(state, image);
  }
}

void MastWorkspaceButton::Refresh() {
  Profile* profile = browser_->GetProfile();
  const bool any = !GetWorkspaces(profile).empty();
  if (GetVisible() != any) {
    SetVisible(any);
    PreferredSizeChanged();
  }
  if (!any) {
    return;
  }
  const std::optional<Workspace> here =
      FindWorkspace(profile, WorkspaceOf(browser_));
  std::u16string tip = u"Workspaces";
  if (here) {
    tip = u"Workspace: " + base::UTF8ToUTF16(here->icon.empty()
                                                 ? here->name
                                                 : here->icon + " " + here->name);
  }
  SetTooltipText(tip);
  UpdateIcon();
}

void MastWorkspaceButton::ShowMenu() {
  if (!GetWidget()) {
    return;
  }
  menu_runner_.reset();
  menu_model_ = WorkspaceSwitcherMenu(browser_);
  if (!menu_model_) {
    return;
  }
  menu_runner_ = std::make_unique<views::MenuRunner>(
      menu_model_.get(), views::MenuRunner::HAS_MNEMONICS);
  menu_runner_->RunMenuAt(GetWidget(), nullptr, GetAnchorBoundsInScreen(),
                          views::MenuAnchorPosition::kTopLeft,
                          ui::mojom::MenuSourceType::kNone);
}

bool MastWorkspaceButton::OnMouseWheel(const ui::MouseWheelEvent& event) {
  if (event.y_offset() == 0) {
    return false;
  }
  // One step per turn of the wheel, however many events it sends. Shared by
  // every window's button: the windows take each other's place under the
  // pointer, so the same turn reaches the next window's button too.
  static base::TimeTicks last_step;
  const base::TimeTicks now = base::TimeTicks::Now();
  if (now - last_step < base::Milliseconds(250)) {
    return true;
  }
  last_step = now;
  // Later: the switch hides this window, and this is still its event.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&MastWorkspaceButton::Step, weak_factory_.GetWeakPtr(),
                     event.y_offset() > 0 ? -1 : 1));
  return true;
}

void MastWorkspaceButton::Step(int step) {
  SwitchWorkspaceBy(browser_, step);
}

BEGIN_METADATA(MastWorkspaceButton)
END_METADATA

}  // namespace mast
