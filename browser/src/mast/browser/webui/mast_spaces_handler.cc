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

int ContainerTabCount(Profile* profile, const std::string& id) {
  int count = 0;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* window) {
        TabStripModel* tabs = window->GetTabStripModel();
        for (int i = 0; i < tabs->count(); ++i) {
          if (ContainerIdOf(tabs->GetWebContentsAt(i)) == id) {
            ++count;
          }
        }
        return true;
      });
  return count;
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
  On("stacksAccordion", &MastSpacesHandler::HandleStacksAccordion);
  On("splitKeys", &MastSpacesHandler::HandleSplitKeys);
  On("sleepMinutes", &MastSpacesHandler::HandleSleepMinutes);
  On("sleepRestored", &MastSpacesHandler::HandleSleepRestored);
  On("sleepOthers", &MastSpacesHandler::HandleSleepOthers);
  On("tile", &MastSpacesHandler::HandleTile);
}

void MastSpacesHandler::OnJavascriptAllowed() {
  prefs_.Init(profile()->GetPrefs());
  for (const char* pref :
       {kContainersPref, kWorkspacesPref, kActiveWorkspacePref,
        kWorkspaceKeysPref, kStacksAccordionPref, kSplitKeysPref}) {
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
    containers.Append(base::DictValue()
                          .Set("id", container.id)
                          .Set("name", container.name)
                          .Set("color", container.color)
                          .Set("tabs", ContainerTabCount(p, container.id)));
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
  const SleepCount sleeping = CountSleeping(p);
  state.Set("sleepMinutes", SleepMinutes());
  state.Set("sleepRestored", RestoredTabsWaitSetting());
  state.Set("tabsTotal", sleeping.tabs);
  state.Set("tabsAsleep", sleeping.asleep);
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

// ["name", color]
void MastSpacesHandler::HandleContainerNew(const base::ListValue& args) {
  AllowJavascript();
  const std::string* name = String(args, 0);
  const std::string clean = name ? Clean(*name, kMaxNameBytes) : std::string();
  if (!clean.empty()) {
    AddContainer(profile(), clean, Int(args, 1).value_or(0));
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
