// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_container_ui.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/singleton_tabs.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tabs/tab.h"
#include "chrome/common/webui_url_constants.h"
#include "content/public/browser/web_contents.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/ui/mast_menu_ids.h"
#include "mast/browser/ui/mast_sleep.h"
#include "mast/browser/ui/mast_tiles.h"
#include "mast/browser/ui/mast_workspaces.h"
#include "mast/common/mast_features.h"
#include "ui/base/models/image_model.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/image/canvas_image_source.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace mast {

namespace {

constexpr int kDotSize = 16;

class DotSource : public gfx::CanvasImageSource {
 public:
  explicit DotSource(SkColor color)
      : gfx::CanvasImageSource(gfx::Size(kDotSize, kDotSize)), color_(color) {}

  // gfx::CanvasImageSource:
  void Draw(gfx::Canvas* canvas) override {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(color_);
    canvas->DrawCircle(gfx::PointF(kDotSize / 2.f, kDotSize / 2.f), 4.5f,
                       flags);
  }

 private:
  const SkColor color_;
};

// One menu for both places: the new tab button's "New container tab" (opens a
// tab) and a tab's "Reopen in container" (moves the tab's page). Its rows are
// the containers, by position in the list at the time the menu was built.
class ContainerMenu : public ui::SimpleMenuModel,
                      public ui::SimpleMenuModel::Delegate {
 public:
  enum Command { kNoContainer = 1000, kManage = 1001 };

  // New tab button.
  explicit ContainerMenu(BrowserWindowInterface* browser)
      : ui::SimpleMenuModel(this), browser_(browser) {
    Build(std::string(), /*with_none=*/false);
  }

  // A tab.
  ContainerMenu(BrowserWindowInterface* browser, tabs::TabInterface* tab)
      : ui::SimpleMenuModel(this),
        browser_(browser),
        tab_(tab->GetWeakPtr()),
        for_tab_(true) {
    Build(ContainerIdOf(tab->GetContents()), /*with_none=*/true);
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command_id) const override {
    // The tab's own container: nothing to do.
    if (!for_tab_) {
      return true;
    }
    if (command_id == kNoContainer) {
      return !current_.empty();
    }
    if (command_id >= 0 &&
        static_cast<size_t>(command_id) < containers_.size()) {
      return containers_[command_id].id != current_;
    }
    return true;
  }

  void ExecuteCommand(int command_id, int event_flags) override {
    if (command_id == kManage) {
      ShowSpacesPage(browser_);
      return;
    }
    std::string id;
    if (command_id != kNoContainer) {
      if (command_id < 0 ||
          static_cast<size_t>(command_id) >= containers_.size()) {
        return;
      }
      id = containers_[command_id].id;
    }
    if (!for_tab_) {
      OpenTabInContainer(browser_, id, GURL());
    } else if (tab_) {
      ReopenInContainer(tab_.get(), id);
    }
  }

 private:
  void Build(const std::string& current, bool with_none) {
    current_ = current;
    containers_ = GetContainers(browser_->GetProfile());
    if (with_none) {
      AddItem(kNoContainer, u"No container");
      if (!containers_.empty()) {
        AddSeparator(ui::NORMAL_SEPARATOR);
      }
    }
    for (size_t i = 0; i < containers_.size(); ++i) {
      AddItemWithIcon(static_cast<int>(i),
                      base::UTF8ToUTF16(containers_[i].name),
                      ColorDot(ContainerSkColor(containers_[i].color)));
    }
    AddSeparator(ui::NORMAL_SEPARATOR);
    AddItem(kManage, containers_.empty() ? u"Make a container…"
                                         : u"Manage containers…");
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  base::WeakPtr<tabs::TabInterface> tab_;
  const bool for_tab_ = false;
  std::string current_;
  std::vector<Container> containers_;
};

}  // namespace

ui::ImageModel ColorDot(SkColor color) {
  return ui::ImageModel::FromImageSkia(
      gfx::CanvasImageSource::MakeImageSkia<DotSource>(color));
}

void PaintContainerMark(gfx::Canvas* canvas, const views::View* tab_view) {
  const Tab* tab = views::AsViewClass<Tab>(tab_view);
  if (!tab) {
    return;
  }
  const tabs::TabInterface* tab_interface = tab->tab_handle().Get();
  content::WebContents* contents =
      tab_interface ? tab_interface->GetContents() : nullptr;
  if (ContainerIdOf(contents).empty()) {
    return;
  }
  const std::optional<Container> container = ContainerOf(contents);
  if (!container) {
    return;
  }
  // Inside the pill, just above its lower edge, short of the round corners.
  gfx::RectF bounds(tab_view->GetLocalBounds());
  const float pill_inset = IsOneRowWindow() ? kOneRowTabPillInset : 0;
  const float side = std::min(12.f, bounds.width() / 4);
  const gfx::RectF line(bounds.x() + side, bounds.bottom() - pill_inset - 4,
                        bounds.width() - 2 * side, 2);
  if (line.width() <= 0) {
    return;
  }
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(ContainerSkColor(container->color));
  canvas->DrawRoundRect(line, 1, flags);
}

content::WebContents* OpenTabInContainer(BrowserWindowInterface* browser,
                                         const std::string& id,
                                         const GURL& url,
                                         int index,
                                         bool foreground) {
  if (!browser) {
    return nullptr;
  }
  NavigateParams params(
      browser, url.is_empty() ? GURL(chrome::kChromeUINewTabURL) : url,
      ui::PAGE_TRANSITION_TYPED);
  params.disposition =
      foreground ? ui::mojom::WindowOpenDisposition::kNewForegroundTab
                 : ui::mojom::WindowOpenDisposition::kNewBackgroundTab;
  params.tabstrip_index = index;
  SetContainerForNextTab(id);
  Navigate(&params);
  TakeContainerForNextTab();  // in case no tab was made
  return params.navigated_or_inserted_contents;
}

void ReopenInContainer(tabs::TabInterface* tab, const std::string& id) {
  content::WebContents* old = tab ? tab->GetContents() : nullptr;
  BrowserWindowInterface* browser =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!old || !browser || ContainerIdOf(old) == id) {
    return;
  }
  TabStripModel* model = browser->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) {
    return;
  }
  const GURL url = old->GetVisibleURL();
  NavigateParams params(
      browser, url.is_empty() ? GURL(chrome::kChromeUINewTabURL) : url,
      ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition =
      tab->IsActivated() ? ui::mojom::WindowOpenDisposition::kNewForegroundTab
                         : ui::mojom::WindowOpenDisposition::kNewBackgroundTab;
  params.tabstrip_index = index + 1;
  params.group = model->GetTabGroupForTab(index);
  if (model->IsTabPinned(index)) {
    params.tabstrip_add_types |= AddTabTypes::ADD_PINNED;
  }
  SetContainerForNextTab(id);
  Navigate(&params);
  TakeContainerForNextTab();
  if (!params.navigated_or_inserted_contents) {
    return;
  }
  const int old_index = model->GetIndexOfWebContents(old);
  if (old_index != TabStripModel::kNoTab) {
    model->CloseWebContentsAt(old_index, TabCloseTypes::CLOSE_NONE);
  }
}

void DeleteContainer(Profile* profile, const std::string& id) {
  if (!profile || !FindContainer(profile, id)) {
    return;
  }
  // Collect first: closing tabs changes the strips being walked.
  std::vector<base::WeakPtr<tabs::TabInterface>> doomed;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* browser) {
        TabStripModel* model = browser->GetTabStripModel();
        for (int i = 0; i < model->count(); ++i) {
          if (ContainerIdOf(model->GetWebContentsAt(i)) == id) {
            doomed.push_back(model->GetTabAtIndex(i)->GetWeakPtr());
          }
        }
        return true;
      });
  // Off the list first, so nothing reopens in it while its tabs close.
  RemoveContainer(profile, id);
  for (const base::WeakPtr<tabs::TabInterface>& tab : doomed) {
    if (!tab) {
      continue;
    }
    BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
    TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
    const int index = model ? model->GetIndexOfTab(tab.get())
                            : static_cast<int>(TabStripModel::kNoTab);
    if (index != TabStripModel::kNoTab) {
      // No "Reopen closed tab" entry: there is nothing left to reopen it in.
      model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
    }
  }
}

void ShowSpacesPage(BrowserWindowInterface* browser, std::string_view tab) {
  if (!browser) {
    return;
  }
  // The page opens the tab named after the "#" (spaces.html).
  std::string url(kSpacesUrl);
  if (!tab.empty()) {
    url.append("#").append(tab);
  }
  ShowSingletonTab(browser, GURL(url));
}

std::vector<std::unique_ptr<ui::SimpleMenuModel>> AddNewTabButtonItems(
    ui::SimpleMenuModel* menu,
    BrowserWindowInterface* browser) {
  std::vector<std::unique_ptr<ui::SimpleMenuModel>> owned;
  if (!browser || !ContainersAvailable(browser->GetProfile())) {
    return owned;
  }
  owned.push_back(std::make_unique<ContainerMenu>(browser));
  menu->AddSeparator(ui::NORMAL_SEPARATOR);
  menu->AddSubMenu(kContainerMenuRow, u"New container tab", owned.back().get());
  if (std::unique_ptr<ui::SimpleMenuModel> workspaces =
          WorkspaceSwitcherMenu(browser)) {
    owned.push_back(std::move(workspaces));
    menu->AddSubMenu(kWorkspaceMenuRow, u"Workspaces", owned.back().get());
  }
  return owned;
}

std::vector<std::unique_ptr<ui::SimpleMenuModel>> AddTabMenuItems(
    ui::SimpleMenuModel* menu,
    TabStripModel* tab_strip,
    tabs::TabHandle tab_handle) {
  std::vector<std::unique_ptr<ui::SimpleMenuModel>> owned;
  tabs::TabInterface* tab = tab_handle.Get();
  BrowserWindowInterface* browser =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!browser) {
    return owned;
  }
  menu->AddSeparator(ui::NORMAL_SEPARATOR);
  // Containers and workspaces aren't for private windows; sleeping is.
  if (ContainersAvailable(browser->GetProfile())) {
    owned.push_back(std::make_unique<ContainerMenu>(browser, tab));
    menu->AddSubMenu(kContainerMenuRow, u"Reopen in container",
                     owned.back().get());
    if (std::unique_ptr<ui::SimpleMenuModel> workspaces =
            WorkspaceMenuForTab(browser, tab_strip, tab_handle)) {
      owned.push_back(std::move(workspaces));
      menu->AddSubMenu(kWorkspaceMenuRow, u"Move to workspace",
                       owned.back().get());
    }
  }
  if (std::unique_ptr<ui::SimpleMenuModel> tiles =
          TileMenuForTab(browser, tab_handle)) {
    owned.push_back(std::move(tiles));
    menu->AddSubMenu(kTileMenuRow, u"Tile", owned.back().get());
  }
  owned.push_back(SleepMenuForTab(browser, tab_handle));
  menu->AddSubMenu(kSleepMenuRow, u"Sleep", owned.back().get());
  return owned;
}

void RepaintTabStrips(Profile* profile) {
  if (!profile) {
    return;
  }
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [](BrowserWindowInterface* browser) {
        if (BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser)) {
          if (views::Widget* widget = view->GetWidget()) {
            widget->GetRootView()->SchedulePaint();
          }
        }
        return true;
      });
}

}  // namespace mast
