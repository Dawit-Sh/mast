// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_spaces_handler.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_put_away.h"
#include "mast/browser/ui/mast_sleep.h"
#include "mast/browser/ui/mast_tiles.h"
#include "mast/browser/ui/mast_workspaces.h"
#include "third_party/skia/include/core/SkColor.h"
#include "url/gurl.h"

namespace mast {

namespace {

// Names are short: they sit in menus.
constexpr size_t kMaxNameBytes = 80;
constexpr size_t kMaxIconBytes = 16;

std::string Clean(const std::string& text, size_t max_bytes) {
  std::string trimmed;
  base::TrimWhitespaceASCII(text, base::TRIM_ALL, &trimmed);
  std::string out;
  base::TruncateUTF8ToByteSize(trimmed, max_bytes, &out);
  return out;
}

const std::string* String(const base::ListValue& args, size_t index) {
  return index < args.size() ? args[index].GetIfString() : nullptr;
}

// JS numbers arrive as int or double.
std::optional<int> Int(const base::ListValue& args, size_t index) {
  if (index >= args.size()) {
    return std::nullopt;
  }
  const std::optional<double> number = args[index].GetIfDouble();
  if (!number || *number < 0 || *number > 1000) {
    return std::nullopt;
  }
  return static_cast<int>(*number);
}

std::optional<bool> Bool(const base::ListValue& args, size_t index) {
  return index < args.size() ? args[index].GetIfBool() : std::nullopt;
}

}  // namespace

MastSpacesHandler::MastSpacesHandler() = default;
MastSpacesHandler::~MastSpacesHandler() = default;

void MastSpacesHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastSpacesHandler::RegisterMessages() {
  On("spacesGet", &MastSpacesHandler::HandleGet);
  On("workspaceNew", &MastSpacesHandler::HandleWorkspaceNew);
  On("workspaceEdit", &MastSpacesHandler::HandleWorkspaceEdit);
  On("workspaceMove", &MastSpacesHandler::HandleWorkspaceMove);
  On("workspaceSwitch", &MastSpacesHandler::HandleWorkspaceSwitch);
  On("workspaceDelete", &MastSpacesHandler::HandleWorkspaceDelete);
  On("workspaceUndo", &MastSpacesHandler::HandleWorkspaceUndo);
  On("workspaceKeys", &MastSpacesHandler::HandleWorkspaceKeys);
  On("containerNew", &MastSpacesHandler::HandleContainerNew);
  On("containerEdit", &MastSpacesHandler::HandleContainerEdit);
  On("containerMove", &MastSpacesHandler::HandleContainerMove);
  On("containerDelete", &MastSpacesHandler::HandleContainerDelete);
  On("containerOpen", &MastSpacesHandler::HandleContainerOpen);
  On("containerKeeps", &MastSpacesHandler::HandleContainerKeeps);
  On("containerSites", &MastSpacesHandler::HandleContainerSites);
  On("containerClear", &MastSpacesHandler::HandleContainerClear);
  On("containerOpenSite", &MastSpacesHandler::HandleContainerOpenSite);
  On("tabShow", &MastSpacesHandler::HandleTabShow);
  On("stacksAccordion", &MastSpacesHandler::HandleStacksAccordion);
  On("splitKeys", &MastSpacesHandler::HandleSplitKeys);
  On("dragToArrange", &MastSpacesHandler::HandleDragToArrange);
  On("sleepMinutes", &MastSpacesHandler::HandleSleepMinutes);
  On("sleepRestored", &MastSpacesHandler::HandleSleepRestored);
  On("sleepOthers", &MastSpacesHandler::HandleSleepOthers);
  On("sleepMaxAwake", &MastSpacesHandler::HandleSleepMaxAwake);
  On("tile", &MastSpacesHandler::HandleTile);
  On("awayPut", &MastSpacesHandler::HandleAwayPut);
  On("awayOpen", &MastSpacesHandler::HandleAwayOpen);
  On("awayForget", &MastSpacesHandler::HandleAwayForget);
  On("awayCopies", &MastSpacesHandler::HandleAwayCopies);
  On("awayCopy", &MastSpacesHandler::HandleAwayCopy);
}

void MastSpacesHandler::OnJavascriptAllowed() {
  prefs_.Init(profile()->GetPrefs());
  for (const char* pref :
       {kContainersPref, kWorkspacesPref, kActiveWorkspacePref,
        kWorkspaceKeysPref, kStacksAccordionPref, kSplitKeysPref,
        kDragToArrangePref,
        kPutAwayPref, kPutAwayCopiesPref}) {
    if (profile()->GetPrefs()->FindPreference(pref)) {
      prefs_.Add(pref, base::BindRepeating(&MastSpacesHandler::Send,
                                           base::Unretained(this)));
    }
  }
}

void MastSpacesHandler::OnJavascriptDisallowed() {
  prefs_.Reset();
}

Profile* MastSpacesHandler::profile() {
  // Spaces belong to the real profile; a private window's page shows them
  // and can't use them (its tabs keep nothing anyway).
  return Profile::FromWebUI(web_ui())->GetOriginalProfile();
}

BrowserWindowInterface* MastSpacesHandler::browser() {
  tabs::TabInterface* tab =
      tabs::TabInterface::MaybeGetFromContents(web_ui()->GetWebContents());
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  return window && window->GetProfile() == profile() ? window : nullptr;
}

void MastSpacesHandler::Send() {
  if (!IsJavascriptAllowed()) {
    return;
  }
  Profile* p = profile();
  PrefService* prefs = p->GetPrefs();

  base::ListValue colors;
  for (const ContainerColor& color : kContainerColors) {
    colors.Append(base::DictValue()
                      .Set("name", base::UTF16ToUTF8(color.name))
                      .Set("hex", base::StringPrintf(
                                      "#%02x%02x%02x", SkColorGetR(color.color),
                                      SkColorGetG(color.color),
                                      SkColorGetB(color.color))));
  }

  const std::string here = WorkspaceOf(browser());
  base::ListValue workspaces;
  for (const Workspace& workspace : GetWorkspaces(p)) {
    workspaces.Append(
        base::DictValue()
            .Set("id", workspace.id)
            .Set("name", workspace.name)
            .Set("icon", workspace.icon)
            .Set("color", workspace.color)
            .Set("open", WorkspaceWindow(p, workspace.id) != nullptr)
            .Set("tabs", WorkspaceTabCount(p, workspace.id))
            .Set("here", workspace.id == here));
  }

  base::ListValue containers;
  for (const Container& container : GetContainers(p)) {
    // Its open tabs, to go to: a container is found again by what is in it.
    base::ListValue open;
    for (const ContainerTab& tab : ContainerTabs(p, container.id)) {
      open.Append(base::DictValue()
                      .Set("tab", tab.tab)
                      .Set("title", base::UTF16ToUTF8(tab.title))
                      .Set("site", tab.site));
    }
    containers.Append(
        base::DictValue()
            .Set("id", container.id)
            .Set("name", container.name)
            .Set("color", container.color)
            .Set("keeps", std::string(ContainerKeepsName(container.keeps)))
            .Set("tabs", static_cast<int>(open.size()))
            .Set("open", std::move(open)));
  }

  base::DictValue state;
  state.Set("colors", std::move(colors));
  state.Set("workspaces", std::move(workspaces));
  state.Set("containers", std::move(containers));
  if (const std::optional<Workspace> deleted = DeletedWorkspace(p)) {
    state.Set("deleted", deleted->name);
  }
  state.Set("keys", prefs->GetString(kWorkspaceKeysPref));
  state.Set("accordion", prefs->GetBoolean(kStacksAccordionPref));
  state.Set("splitKeys", prefs->GetBoolean(kSplitKeysPref));
  state.Set("dragToArrange", prefs->GetBoolean(kDragToArrangePref));
  const SleepCount sleeping = CountSleeping(p);
  state.Set("sleepMinutes", SleepMinutes());
  state.Set("sleepRestored", RestoredTabsWaitSetting());
  state.Set("sleepMaxAwake", MaxAwakeTabs());
  state.Set("tabsTotal", sleeping.tabs);
  state.Set("tabsAsleep", sleeping.asleep);
  // Tabs put away (mast_put_away.h). Not in a private window.
  state.Set("awayOn", PutAwayAvailable(profile()));
  state.Set("away", PutAwayList(profile()));
  state.Set("awayCount", PutAwayCount(browser()));
  state.Set("awayCopies",
            PutAwayAvailable(profile()) &&
                profile()->GetPrefs()->GetBoolean(kPutAwayCopiesPref));
  CallJavascriptFunction("mastSpaces", state);
}

void MastSpacesHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  Send();
}

// ["name"]: empty gets "Workspace N".
void MastSpacesHandler::HandleWorkspaceNew(const base::ListValue& args) {
  AllowJavascript();
  const std::string* name = String(args, 0);
  if (BrowserWindowInterface* window = browser()) {
    NewWorkspace(window, name ? Clean(*name, kMaxNameBytes) : std::string());
  }
  Send();
}

// ["id", "name", "icon", color]
void MastSpacesHandler::HandleWorkspaceEdit(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::string* name = String(args, 1);
  const std::string* icon = String(args, 2);
  const std::optional<int> color = Int(args, 3);
  if (id && name && icon && color) {
    const std::string clean = Clean(*name, kMaxNameBytes);
    if (!clean.empty()) {
      EditWorkspace(profile(), *id, clean, Clean(*icon, kMaxIconBytes), *color);
    }
  }
  Send();
}

// ["id", to]: its new place in the list.
void MastSpacesHandler::HandleWorkspaceMove(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::optional<int> to = Int(args, 1);
  if (id && to) {
    MoveWorkspace(profile(), *id, static_cast<size_t>(*to));
  }
  Send();
}

void MastSpacesHandler::HandleWorkspaceSwitch(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  BrowserWindowInterface* window = browser();
  if (id && window) {
    SwitchToWorkspace(window, *id);
  }
  Send();
}

void MastSpacesHandler::HandleWorkspaceDelete(const base::ListValue& args) {
  AllowJavascript();
  if (const std::string* id = String(args, 0)) {
    // May close the window this page is in; then there is nobody to answer.
    DeleteWorkspace(profile(), *id);
  }
  Send();
}

void MastSpacesHandler::HandleWorkspaceUndo(const base::ListValue& args) {
  AllowJavascript();
  UndoDeleteWorkspace(profile());
  Send();
}

// ["ctrl+shift" | "ctrl+alt" | "alt+shift" | "off"]
void MastSpacesHandler::HandleWorkspaceKeys(const base::ListValue& args) {
  AllowJavascript();
  const std::string* keys = String(args, 0);
  if (keys && (*keys == "ctrl+shift" || *keys == "ctrl+alt" ||
               *keys == "alt+shift" || *keys == "off")) {
    profile()->GetPrefs()->SetString(kWorkspaceKeysPref, *keys);
  }
  Send();
}

// ["name", color, "keep" | "tabs" | "quit"]
void MastSpacesHandler::HandleContainerNew(const base::ListValue& args) {
  AllowJavascript();
  const std::string* name = String(args, 0);
  const std::string clean = name ? Clean(*name, kMaxNameBytes) : std::string();
  if (!clean.empty()) {
    const std::string* keeps = String(args, 2);
    AddContainer(profile(), clean, Int(args, 1).value_or(0),
                 ContainerKeepsFromName(keeps ? *keeps : std::string()));
  }
  Send();
}

// ["id", "keep" | "tabs" | "quit"]. Between kept and temporary the page asked
// first: what the container held is erased and its tabs reload.
void MastSpacesHandler::HandleContainerKeeps(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::string* keeps = String(args, 1);
  if (id && keeps) {
    SetContainerKeeps(profile(), *id, ContainerKeepsFromName(*keeps));
  }
  Send();
}

// ["id"]: answered with mastContainerSites(id, ["site", ...]), the sites the
// container holds cookies for.
void MastSpacesHandler::HandleContainerSites(const base::ListValue& args) {
  AllowJavascript();
  if (const std::string* id = String(args, 0)) {
    GetContainerSites(profile(), *id,
                      base::BindOnce(&MastSpacesHandler::SendSites,
                                     weak_factory_.GetWeakPtr(), *id));
  }
}

void MastSpacesHandler::SendSites(const std::string& id,
                                  std::vector<std::string> sites) {
  if (!IsJavascriptAllowed()) {
    return;
  }
  base::ListValue list;
  for (std::string& site : sites) {
    list.Append(std::move(site));
  }
  CallJavascriptFunction("mastContainerSites", base::Value(id), list);
}

// ["id", "cookies" | "cache" | "data" | "all", "site" or ""]. The page asked
// first where it matters. Answered with mastContainerCleared(id, what, site)
// and the sites again.
void MastSpacesHandler::HandleContainerClear(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::string* what = String(args, 1);
  const std::string* site = String(args, 2);
  if (!id || !what) {
    return;
  }
  ContainerData data;
  if (*what == "cookies") {
    data = ContainerData::kCookies;
  } else if (*what == "cache") {
    data = ContainerData::kCache;
  } else if (*what == "data") {
    data = ContainerData::kSiteData;
  } else if (*what == "all") {
    data = ContainerData::kEverything;
  } else {
    return;
  }
  const std::string where = site ? *site : std::string();
  ClearContainerData(profile(), *id, data, where,
                     base::BindOnce(&MastSpacesHandler::AfterClear,
                                    weak_factory_.GetWeakPtr(), *id, *what,
                                    where));
}

void MastSpacesHandler::AfterClear(const std::string& id,
                                   const std::string& what,
                                   const std::string& site) {
  // What its tabs show is from before: signed in on screen, signed out in
  // fact. The cache changes nothing you can see.
  if (what != "cache") {
    ReloadContainerTabs(profile(), id, site);
  }
  if (!IsJavascriptAllowed()) {
    return;
  }
  CallJavascriptFunction("mastContainerCleared", base::Value(id),
                         base::Value(what), base::Value(site));
  GetContainerSites(profile(), id,
                    base::BindOnce(&MastSpacesHandler::SendSites,
                                   weak_factory_.GetWeakPtr(), id));
}

// ["id", "site"]: the site in a new tab of the container.
void MastSpacesHandler::HandleContainerOpenSite(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::string* site = String(args, 1);
  BrowserWindowInterface* window = browser();
  if (!id || !site || !window || !FindContainer(profile(), *id)) {
    return;
  }
  const GURL url("https://" + *site);
  if (url.is_valid() && url.host() == *site) {
    OpenTabInContainer(window, *id, url);
  }
  Send();
}

// [tab]: one of the "open" tabs of a container in the state.
void MastSpacesHandler::HandleTabShow(const base::ListValue& args) {
  AllowJavascript();
  // A tab's id is a big number: not for Int(), which is for small ones.
  const std::optional<double> tab =
      args.empty() ? std::nullopt : args[0].GetIfDouble();
  if (tab && *tab >= 0 && *tab <= 2147483647.0) {
    ShowTab(browser(), static_cast<int>(*tab));
  }
  Send();
}

// ["id", "name", color]
void MastSpacesHandler::HandleContainerEdit(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::string* name = String(args, 1);
  const std::optional<int> color = Int(args, 2);
  if (id && name && color) {
    const std::string clean = Clean(*name, kMaxNameBytes);
    if (!clean.empty() && EditContainer(profile(), *id, clean, *color)) {
      // Its tabs' line changes colour.
      RepaintTabStrips(profile());
    }
  }
  Send();
}

void MastSpacesHandler::HandleContainerMove(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  const std::optional<int> to = Int(args, 1);
  if (id && to) {
    MoveContainer(profile(), *id, static_cast<size_t>(*to));
  }
  Send();
}

// The page asked "are you sure" first: this closes the container's tabs and
// erases what it stored.
void MastSpacesHandler::HandleContainerDelete(const base::ListValue& args) {
  AllowJavascript();
  // The page's own tab can be one of the container's (a container tab that
  // was sent here): closing it deletes this handler.
  const base::WeakPtr<MastSpacesHandler> self = weak_factory_.GetWeakPtr();
  if (const std::string* id = String(args, 0)) {
    DeleteContainer(profile(), *id);
  }
  if (self) {
    Send();
  }
}

void MastSpacesHandler::HandleContainerOpen(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  BrowserWindowInterface* window = browser();
  if (id && window && FindContainer(profile(), *id)) {
    OpenTabInContainer(window, *id, GURL());
  }
  Send();
}

void MastSpacesHandler::HandleStacksAccordion(const base::ListValue& args) {
  AllowJavascript();
  if (const std::optional<bool> on = Bool(args, 0)) {
    profile()->GetPrefs()->SetBoolean(kStacksAccordionPref, *on);
  }
  Send();
}

void MastSpacesHandler::HandleSplitKeys(const base::ListValue& args) {
  AllowJavascript();
  if (const std::optional<bool> on = Bool(args, 0)) {
    profile()->GetPrefs()->SetBoolean(kSplitKeysPref, *on);
  }
  Send();
}

void MastSpacesHandler::HandleDragToArrange(const base::ListValue& args) {
  AllowJavascript();
  if (const std::optional<bool> on = Bool(args, 0)) {
    profile()->GetPrefs()->SetBoolean(kDragToArrangePref, *on);
  }
  Send();
}

void MastSpacesHandler::HandleSleepMinutes(const base::ListValue& args) {
  AllowJavascript();
  if (const std::optional<int> minutes = Int(args, 0)) {
    SetSleepMinutes(*minutes);
  }
  Send();
}

void MastSpacesHandler::HandleSleepRestored(const base::ListValue& args) {
  AllowJavascript();
  if (const std::optional<bool> wait = Bool(args, 0)) {
    SetRestoredTabsWaitSetting(*wait);
  }
  Send();
}

// The window's other tabs: this page is the one in front, so it stays.
// []: this window's tabs go on the list.
void MastSpacesHandler::HandleAwayPut(const base::ListValue& args) {
  AllowJavascript();
  // The page that asked is the list: it stays in front as it is.
  PutWindowTabsAway(browser(), /*show_list=*/false);
  Send();
}

// A group's tab number: small, or -1 for the whole group.
static std::optional<int> AwayNumber(const base::ListValue& args,
                                     size_t index) {
  const std::optional<double> number =
      index < args.size() ? args[index].GetIfDouble() : std::nullopt;
  if (!number || *number < -1 || *number > 100000) {
    return std::nullopt;
  }
  return static_cast<int>(*number);
}

// ["group", n or -1, in front]
void MastSpacesHandler::HandleAwayOpen(const base::ListValue& args) {
  AllowJavascript();
  const std::string* group = String(args, 0);
  const std::optional<int> n = AwayNumber(args, 1);
  if (group && n) {
    OpenPutAway(browser(), *group, *n,
                args.size() > 2 && args[2].GetIfBool().value_or(false));
  }
  Send();
}

// ["group", n or -1]. The page asked first for a whole group.
void MastSpacesHandler::HandleAwayForget(const base::ListValue& args) {
  AllowJavascript();
  const std::string* group = String(args, 0);
  const std::optional<int> n = AwayNumber(args, 1);
  if (group && n) {
    ForgetPutAway(profile(), *group, *n);
  }
  Send();
}

// [on]
void MastSpacesHandler::HandleAwayCopies(const base::ListValue& args) {
  AllowJavascript();
  if (!args.empty() && args[0].is_bool() && PutAwayAvailable(profile())) {
    profile()->GetPrefs()->SetBoolean(kPutAwayCopiesPref, args[0].GetBool());
  }
  Send();
}

// ["group", n]: the offline copy, in a new tab.
void MastSpacesHandler::HandleAwayCopy(const base::ListValue& args) {
  AllowJavascript();
  const std::string* group = String(args, 0);
  const std::optional<int> n = AwayNumber(args, 1);
  if (group && n && *n >= 0) {
    OpenPutAwayCopy(browser(), *group, *n);
  }
}

// [tabs]: the most left awake at once, 0 for no limit.
void MastSpacesHandler::HandleSleepMaxAwake(const base::ListValue& args) {
  AllowJavascript();
  if (const std::optional<int> tabs = Int(args, 0)) {
    SetMaxAwakeTabs(*tabs);
  }
  Send();
}

void MastSpacesHandler::HandleSleepOthers(const base::ListValue& args) {
  AllowJavascript();
  SleepOtherTabs(browser());
  Send();
}

// For scripts (the first-run test), which can't select tabs or press the
// keys: ["columns" | "rows" | "grid", [address, ...]] tiles this window's
// tabs that show those addresses; with no addresses, untiles the window.
// People tile from a tab's menu or with the keys.
void MastSpacesHandler::HandleTile(const base::ListValue& args) {
  AllowJavascript();
  BrowserWindowInterface* window = browser();
  const std::string* how = String(args, 0);
  const base::ListValue* addresses =
      args.size() > 1 ? args[1].GetIfList() : nullptr;
  if (window && how && addresses) {
    TabStripModel* model = window->GetTabStripModel();
    std::vector<tabs::TabInterface*> found;
    for (const base::Value& address : *addresses) {
      for (int i = 0; address.is_string() && i < model->count(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (tab->GetContents()->GetLastCommittedURL().spec() ==
                address.GetString() &&
            !std::ranges::contains(found, tab)) {
          found.push_back(tab);
          break;
        }
      }
    }
    if (addresses->empty()) {
      UntileAll(window);
    } else if (found.size() == addresses->size()) {
      TileTabs(window, found,
               *how == "rows"   ? TileLayout::kRows
               : *how == "grid" ? TileLayout::kGrid
                                : TileLayout::kColumns);
    }
  }
  Send();
}

}  // namespace mast
