// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_container_chip.h"

#include <optional>
#include <string>

#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/common/mast_product.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/gfx/text_elider.h"

namespace mast {

namespace {

// A long name is cut: the tabs need the row more than the chip does. The
// whole name is in the tooltip.
constexpr size_t kMaxNameLength = 18;

}  // namespace

MastContainerChip::MastContainerChip(BrowserWindowInterface* browser)
    : ToolbarButton(base::BindRepeating(&MastContainerChip::ShowContainers,
                                        base::Unretained(this))),
      browser_(browser) {
  // The dot first, then the name (a toolbar button puts its picture last).
  SetHorizontalAlignment(gfx::ALIGN_LEFT);
  browser_->GetTabStripModel()->AddObserver(this);
  prefs_.Init(browser_->GetProfile()->GetPrefs());
  // Renamed, recoloured, made temporary, deleted.
  prefs_.Add(kContainersPref, base::BindRepeating(&MastContainerChip::Refresh,
                                                  base::Unretained(this)));
  Refresh();
}

MastContainerChip::~MastContainerChip() = default;

void MastContainerChip::UpdateIcon() {
  const ui::ImageModel image = ColorDot(color_, temporary_);
  for (ButtonState state : {ButtonState::STATE_NORMAL,
                            ButtonState::STATE_HOVERED,
                            ButtonState::STATE_PRESSED}) {
    SetImageModel(state, image);
  }
}

void MastContainerChip::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  // A sleeping tab's page is replaced when it wakes: the same container, but
  // look again all the same.
  if (selection.active_tab_changed() ||
      change.type() == TabStripModelChange::kReplaced) {
    Refresh();
  }
}

void MastContainerChip::Refresh() {
  const std::optional<Container> container =
      ContainerOf(browser_->GetTabStripModel()->GetActiveWebContents());
  const bool show = container.has_value();
  if (GetVisible() != show) {
    SetVisible(show);
    PreferredSizeChanged();
  }
  if (!show) {
    return;
  }
  const std::u16string name = base::UTF8ToUTF16(container->name);
  // No highlight colour: the name in the toolbar's own text colour.
  SetHighlight(gfx::TruncateString(name, kMaxNameLength, gfx::CHARACTER_BREAK),
               std::nullopt);
  std::u16string tip = u"Container: " + name;
  if (container->keeps == ContainerKeeps::kUntilTabsClose) {
    tip += u"\nTemporary: forgets when its last tab closes";
  } else if (container->keeps == ContainerKeeps::kUntilQuit) {
    tip += std::u16string(u"\nTemporary: forgets when ") + kProductName16 +
           u" closes";
  }
  SetTooltipText(tip);
  color_ = ContainerSkColor(container->color);
  temporary_ = container->temporary();
  UpdateIcon();
  PreferredSizeChanged();
}

void MastContainerChip::ShowContainers() {
  // Straight to this container: its open tabs, its sign-ins, its kind.
  content::WebContents* contents =
      browser_->GetTabStripModel()->GetActiveWebContents();
  const std::string id = contents ? ContainerIdOf(contents) : std::string();
  ShowSpacesPage(browser_, id.empty() ? "containers" : "containers/" + id);
}

BEGIN_METADATA(MastContainerChip)
END_METADATA

}  // namespace mast
