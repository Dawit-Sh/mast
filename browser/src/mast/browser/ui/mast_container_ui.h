// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_CONTAINER_UI_H_
#define MAST_BROWSER_UI_MAST_CONTAINER_UI_H_

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "components/tabs/public/tab_interface.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/common/mast_product.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/menus/simple_menu_model.h"

class BrowserWindowInterface;
class GURL;
class Profile;
class TabStripModel;

namespace content {
class WebContents;
}  // namespace content

namespace gfx {
class Canvas;
}  // namespace gfx

namespace ui {
class ImageModel;
}  // namespace ui

namespace views {
class View;
}  // namespace views

// What you see and click of tab containers
// (mast/browser/containers/mast_containers.h): the coloured line on a
// container tab, "New container tab" on the new tab button, "Reopen in
// container" on a tab, and the actions behind them. The list itself is edited
// on chrome://mast/spaces (mast/browser/webui/mast_ui.cc).
namespace mast {

// Where containers and workspaces are made, renamed, coloured, reordered and
// deleted.
inline constexpr char kSpacesUrl[] = "chrome://" MAST_PAGES_HOST "/spaces";

// A small filled circle in `color`, for menu rows. `ring`: only its outline,
// the mark of a temporary container.
ui::ImageModel ColorDot(SkColor color, bool ring = false);

// The line that marks a container tab, in the container's colour: 2px along
// the foot of the tab, in dashes if the container is temporary.
// (HorizontalTabStyleViews::PaintTab, after the tab's own background.)
// `tab_view` is the Tab being painted.
void PaintContainerMark(gfx::Canvas* canvas, const views::View* tab_view);

// A new tab in container `id` (empty: a plain tab), showing `url` (empty: the
// new tab page). `index` -1: at the end. Returns the tab's contents.
content::WebContents* OpenTabInContainer(BrowserWindowInterface* browser,
                                         const std::string& id,
                                         const GURL& url,
                                         int index = -1,
                                         bool foreground = true);

// The tab's page again, in container `id` (empty: in none), in the same place
// (group and pin kept); the old tab closes. A page can't change container in
// place: its storage is chosen when the tab is made. History and form entries
// don't come along, by design: they belong to the old container.
// `even_if_same`: also when the tab is in `id` already (the container moved
// between disk and memory, SetContainerKeeps).
void ReopenInContainer(tabs::TabInterface* tab,
                       const std::string& id,
                       bool even_if_same = false);

// The open tabs of container `id` in the profile's windows, a parked
// workspace's included.
struct ContainerTab {
  int tab = 0;  // the tab's session id, for ShowTab
  std::u16string title;
  std::string site;  // its address's host
};
std::vector<ContainerTab> ContainerTabs(Profile* profile, const std::string& id);
int ContainerTabCount(Profile* profile, const std::string& id);
// Goes to the tab with session id `tab`: in `from`'s window, in another
// window, or in a workspace that is parked (which then comes to the front).
bool ShowTab(BrowserWindowInterface* from, int tab);

// Changes how long container `id` keeps what it stores (mast_containers.h,
// ContainerKeeps). Between kept and temporary the container moves between
// disk and memory: its tabs are reopened in place, signed out, and what the
// old place held is erased. The page asked first.
void SetContainerKeeps(Profile* profile,
                       const std::string& id,
                       ContainerKeeps keeps);

// Loads the open tabs of container `id` again, the ones on `site` (a
// registrable domain) or all of them if `site` is empty: after its sign-ins
// were cleared, what a tab shows is from before. A sleeping tab is left
// asleep; it loads fresh when it wakes.
void ReloadContainerTabs(Profile* profile,
                         const std::string& id,
                         std::string_view site);

// Starts emptying the profile's "until its tabs close" containers: a moment
// after a tab has closed, the ones with no tab left forget what they stored.
// Once per profile; again is free.
void WatchContainers(Profile* profile);

// Closes every tab of container `id` in the profile's windows, then deletes
// the container and what it stored. There is no undo: the caller asked first.
void DeleteContainer(Profile* profile, const std::string& id);

// Opens chrome://mast/spaces, or switches to it if it's open.
void ShowSpacesPage(BrowserWindowInterface* browser,
                    std::string_view tab = std::string_view());

// The new tab button's menu (NewTabButtonMenuModel): adds "New container
// tab" and "Workspaces" (mast_workspaces.h). The caller keeps the returned
// submenus for as long as its menu lives.
std::vector<std::unique_ptr<ui::SimpleMenuModel>> AddNewTabButtonItems(
    ui::SimpleMenuModel* menu,
    BrowserWindowInterface* browser);

// A tab's menu (TabMenuModel::Build): adds "Reopen in container", "Move to
// workspace" (mast_workspaces.h) and "Sleep" (mast_sleep.h). The same
// ownership.
std::vector<std::unique_ptr<ui::SimpleMenuModel>> AddTabMenuItems(
    ui::SimpleMenuModel* menu,
    TabStripModel* tab_strip,
    tabs::TabHandle tab);

// Repaints every tab strip of the profile (a container's colour changed).
void RepaintTabStrips(Profile* profile);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_CONTAINER_UI_H_
