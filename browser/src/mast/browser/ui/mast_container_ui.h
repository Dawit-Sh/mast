// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_CONTAINER_UI_H_
#define MAST_BROWSER_UI_MAST_CONTAINER_UI_H_

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "components/tabs/public/tab_interface.h"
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
inline constexpr char kSpacesUrl[] = "chrome://mast/spaces";

// A small filled circle in `color`, for menu rows.
ui::ImageModel ColorDot(SkColor color);

// The line that marks a container tab, in the container's colour: 2px along
// the foot of the tab. (HorizontalTabStyleViews::PaintTab, after the tab's
// own background.) `tab_view` is the Tab being painted.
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
void ReopenInContainer(tabs::TabInterface* tab, const std::string& id);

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
