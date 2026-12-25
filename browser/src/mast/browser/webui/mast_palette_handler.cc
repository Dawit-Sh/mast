// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_palette_handler.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/autocomplete/autocomplete_classifier_factory.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_live_tab_context.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/bookmarks/browser/titled_url_match.h"
#include "components/bookmarks/browser/titled_url_node.h"
#include "components/history/core/browser/history_service.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/omnibox/browser/autocomplete_classifier.h"
#include "components/omnibox/browser/autocomplete_match.h"
#include "components/query_parser/query_parser.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/session_id.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/sessions/core/tab_restore_types.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/ui/mast_command_palette.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_put_away.h"
#include "mast/browser/ui/mast_reading.h"
#include "mast/browser/ui/mast_sleep.h"
#include "mast/browser/ui/mast_tiles.h"
#include "mast/browser/ui/mast_workspaces.h"
#include "mast/common/mast_product.h"
#include "third_party/metrics_proto/omnibox_event.pb.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

namespace mast {

namespace {

// How many of each are listed. Enough to find anything by typing two letters
// more; few enough that the page never has a long list to build.
constexpr size_t kMostClosed = 25;
constexpr size_t kMostBookmarks = 8;
constexpr int kMostHistory = 10;

// Chromium's own commands, by the name people look for. `keys` is shown on
// the row; `words` are other things someone might type. {name} is the
// browser's name.
struct Command {
  int id;
  const char* label;
  const char* keys;
  const char* words;
};
constexpr Command kCommands[] = {
    {IDC_NEW_TAB, "New tab", "Ctrl+T", ""},
    {IDC_NEW_WINDOW, "New window", "Ctrl+N", ""},
    {IDC_NEW_INCOGNITO_WINDOW, "New private window", "Ctrl+Shift+N",
     "incognito"},
    {IDC_MANAGE_CHROME_PROFILES, "Manage profiles", "",
     "people accounts switch profile users"},
    {IDC_ADD_NEW_PROFILE, "Add a profile", "", "people new user"},
    {IDC_OPEN_GUEST_PROFILE, "Open a guest window", "", "guest profile"},
    {IDC_RESTORE_TAB, "Reopen the last closed tab", "Ctrl+Shift+T",
     "undo close restore"},
    {IDC_CLOSE_TAB, "Close this tab", "Ctrl+W", ""},
    {IDC_DUPLICATE_TAB, "Duplicate this tab", "", "copy clone"},
    {IDC_WINDOW_PIN_TAB, "Pin or unpin this tab", "", ""},
    {IDC_MOVE_TAB_TO_NEW_WINDOW, "Move this tab to a new window", "",
     "detach tear off"},
    {IDC_RELOAD, "Reload", "Ctrl+R", "refresh"},
    {IDC_RELOAD_BYPASSING_CACHE, "Reload without the cache", "Ctrl+Shift+R",
     "hard refresh"},
    {IDC_FOCUS_LOCATION, "Go to the address bar", "Ctrl+L", "url omnibox"},
    {IDC_FIND, "Find on this page", "Ctrl+F", "search text"},
    {IDC_COPY_URL, "Copy this page's address", "", "link url"},
    {IDC_BOOKMARK_THIS_TAB, "Bookmark this tab", "Ctrl+D",
     "save favourite favorite"},
    {IDC_SHOW_BOOKMARK_MANAGER, "Bookmarks", "Ctrl+Shift+O",
     "manager favourites favorites"},
    {IDC_SHOW_BOOKMARK_BAR, "Show or hide the bookmarks bar", "Ctrl+Shift+B",
     ""},
    {IDC_SHOW_HISTORY, "History", "Ctrl+H", "visited"},
    {IDC_SHOW_DOWNLOADS, "Downloads", "Ctrl+J", "files"},
    {IDC_OPTIONS, "Settings", "", "preferences options"},
    {IDC_MANAGE_EXTENSIONS, "Extensions", "", "add-ons addons plugins"},
    {IDC_SHOW_PASSWORD_MANAGER, "Passwords", "", "logins accounts keys"},
    {IDC_CLEAR_BROWSING_DATA, "Delete browsing data", "Ctrl+Shift+Del",
     "clear history cookies cache"},
    {IDC_IMPORT_SETTINGS, "Import bookmarks and settings", "",
     "move from another browser"},
    {IDC_PRINT, "Print", "Ctrl+P", ""},
    {IDC_SAVE_PAGE, "Save this page as", "Ctrl+S", "download"},
    {IDC_ZOOM_PLUS, "Zoom in", "Ctrl +", "bigger larger"},
    {IDC_ZOOM_MINUS, "Zoom out", "Ctrl -", "smaller"},
    {IDC_ZOOM_NORMAL, "Reset zoom", "Ctrl+0", "actual size 100"},
    {IDC_FULLSCREEN, "Full screen", "F11", ""},
    {IDC_DEV_TOOLS, "Developer tools", "Ctrl+Shift+I", "inspect devtools"},
    {IDC_VIEW_SOURCE, "View this page's source", "Ctrl+U", "html code"},
    {IDC_TASK_MANAGER, "Task manager", "Shift+Esc",
     "memory processes what is slow"},
    {IDC_OPEN_FILE, "Open a file", "Ctrl+O", ""},
    {IDC_CARET_BROWSING_TOGGLE, "Caret browsing", "F7",
     "keyboard text cursor"},
    {IDC_ABOUT, "About {name}", "", "version update"},
    {IDC_CLOSE_WINDOW, "Close this window", "Ctrl+Shift+W", ""},
    {IDC_EXIT, "Quit {name}", "", "exit close everything"},
};

std::string Css(SkColor color) {
  return base::StringPrintf("#%02x%02x%02x", SkColorGetR(color),
                            SkColorGetG(color), SkColorGetB(color));
}

std::string Named(std::string text) {
  base::ReplaceSubstringsAfterOffset(&text, 0, "{name}", kProductName);
  return text;
}

base::DictValue Row(std::string_view id,
                    std::string label,
                    std::string_view keys = std::string_view(),
                    std::string_view words = std::string_view()) {
  return base::DictValue()
      .Set("id", id)
      .Set("label", std::move(label))
      .Set("keys", keys)
      .Set("words", words);
}

// A tab with nothing in it yet: what is typed may as well open here.
bool IsEmptyTab(content::WebContents* contents) {
  if (!contents) {
    return false;
  }
  const GURL& url = contents->GetVisibleURL();
  return url.is_empty() || url.IsAboutBlank() ||
         url == GURL("chrome://newtab/") ||
         url == GURL("chrome://new-tab-page/");
}

base::ListValue Tabs(BrowserWindowInterface* window) {
  base::ListValue list;
  auto add = [&](BrowserWindowInterface* browser) {
    if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
      return;
    }
    TabStripModel* model = browser->GetTabStripModel();
    const std::string workspace = WorkspaceOf(browser);
    for (int i = 0; i < model->count(); ++i) {
      content::WebContents* contents = model->GetWebContentsAt(i);
      if (!contents) {
        continue;
      }
      base::DictValue tab;
      tab.Set("id", sessions::SessionTabHelper::IdForTab(contents).id());
      tab.Set("title", base::UTF16ToUTF8(contents->GetTitle()));
      tab.Set("url", contents->GetVisibleURL().spec());
      tab.Set("here", browser == window);
      tab.Set("active",
              browser == window && i == model->active_index());
      tab.Set("asleep", IsAsleep(contents));
      tab.Set("pinned", model->IsTabPinned(i));
      tab.Set("playing", contents->IsCurrentlyAudible());
      tab.Set("workspace", workspace);
      if (std::optional<Container> container = ContainerOf(contents)) {
        tab.Set("container", container->name);
        tab.Set("color", Css(ContainerSkColor(container->color)));
        tab.Set("temporary", container->temporary());
      }
      list.Append(std::move(tab));
    }
  };
  // This window's first, in the order of its tab strip; then the others.
  add(window);
  ProfileBrowserCollection::GetForProfile(window->GetProfile())
      ->ForEach([&](BrowserWindowInterface* browser) {
        if (browser != window) {
          add(browser);
        }
        return true;
      });
  return list;
}

base::ListValue Workspaces(BrowserWindowInterface* window) {
  base::ListValue list;
  Profile* profile = window->GetProfile();
  const std::string front = ActiveWorkspace(profile);
  for (const Workspace& workspace : GetWorkspaces(profile)) {
    list.Append(base::DictValue()
                    .Set("id", workspace.id)
                    .Set("name", workspace.name)
                    .Set("icon", workspace.icon)
                    .Set("color", Css(ContainerSkColor(workspace.color)))
                    .Set("tabs", WorkspaceTabCount(profile, workspace.id))
                    .Set("front", workspace.id == front));
  }
  return list;
}

base::ListValue Closed(Profile* profile) {
  base::ListValue list;
  sessions::TabRestoreService* service =
      TabRestoreServiceFactory::GetForProfile(profile);
  if (!service) {
    return list;  // a private window keeps none
  }
  auto of_tab = [](const sessions::tab_restore::Tab& tab, base::DictValue& row) {
    if (tab.navigations.empty()) {
      return false;
    }
    const sessions::SerializedNavigationEntry& entry =
        tab.navigations[tab.normalized_navigation_index()];
    row.Set("title", base::UTF16ToUTF8(entry.title()));
    row.Set("url", entry.virtual_url().spec());
    return true;
  };
  auto of_many = [&](const std::vector<std::unique_ptr<
                         sessions::tab_restore::Tab>>& tabs,
                     const char* what, base::DictValue& row) {
    if (tabs.empty() || !of_tab(*tabs.front(), row)) {
      return false;
    }
    row.Set("what", what);
    row.Set("count", static_cast<int>(tabs.size()));
    return true;
  };
  for (const auto& entry : service->entries()) {
    if (list.size() >= kMostClosed) {
      break;
    }
    base::DictValue row;
    row.Set("id", entry->id.id());
    bool ok = false;
    switch (entry->type) {
      case sessions::tab_restore::TAB:
        ok = of_tab(static_cast<const sessions::tab_restore::Tab&>(*entry),
                    row);
        break;
      case sessions::tab_restore::WINDOW:
        ok = of_many(
            static_cast<const sessions::tab_restore::Window&>(*entry).tabs,
            "window", row);
        break;
      case sessions::tab_restore::GROUP:
        ok = of_many(
            static_cast<const sessions::tab_restore::Group&>(*entry).tabs,
            "stack", row);
        break;
      case sessions::tab_restore::SPLIT:
        ok = of_many(
            static_cast<const sessions::tab_restore::Split&>(*entry).tabs,
            "split", row);
        break;
    }
    if (ok) {
      list.Append(std::move(row));
    }
  }
  return list;
}

base::ListValue Commands(BrowserWindowInterface* window) {
  base::ListValue list;
  Profile* profile = window->GetProfile();
  const bool is_private = profile->IsOffTheRecord();

  for (const Command& command : kCommands) {
    if (chrome::IsCommandEnabled(window, command.id)) {
      list.Append(Row("c:" + base::NumberToString(command.id),
                      Named(command.label), command.keys, command.words));
    }
  }

  // Deck's own. Listed only when they would do something.
  const size_t workspaces = GetWorkspaces(profile).size();
  if (!is_private) {
    list.Append(Row("d:workspace-new", "New workspace", "", "space desk"));
    if (workspaces > 1) {
      list.Append(Row("d:workspace-next", "Next workspace", "", "switch"));
      list.Append(
          Row("d:workspace-previous", "Previous workspace", "", "switch"));
    }
    list.Append(Row("d:spaces", "Workspaces and containers", "",
                    "manage spaces accounts cookies sign out"));
  }
  const int tabs = window->GetTabStripModel()->count();
  if (tabs > 1) {
    list.Append(Row("d:sleep-others", "Put the other tabs to sleep", "",
                    "hibernate memory free ram discard"));
    list.Append(Row("d:tile-columns", "Split view: side by side", "Ctrl+F9",
                    "tile columns two pages"));
    list.Append(Row("d:tile-rows", "Split view: one above the other",
                    "Ctrl+F8", "tile rows"));
    list.Append(Row("d:tile-grid", "Split view: grid", "Ctrl+F7",
                    "tile four pages"));
    list.Append(Row("d:untile", "End split view", "", "untile one page"));
  }
  if (PutAwayAvailable(profile) && PutAwayCount(window) > 0) {
    list.Append(Row("d:put-away", "Put this window's tabs away", "",
                    "onetab list save close all"));
  }
  list.Append(Row("d:blocks", "Blocked sites", "",
                  "blocklist distractions focus"));
  list.Append(Row("d:health", "Health: crashes and connection", "",
                  "what happened crash log offline"));
  list.Append(Row("d:notes", "Notes", "", "markdown write memo todo"));
  if (!profile->IsOffTheRecord()) {
    list.Append(Row("d:feeds", "Feeds", "",
                    "rss atom news follow subscribe reader"));
  }
  if (ReadingAvailable(profile)) {
    list.Append(Row("d:reading", "Reading list", "",
                    "read later saved pages copies offline"));
    content::WebContents* front =
        window->GetTabStripModel()->GetActiveWebContents();
    if (front && front->GetLastCommittedURL().SchemeIsHTTPOrHTTPS()) {
      list.Append(Row("d:read-later", "Add this page to the reading list", "",
                      "read later save keep copy offline snapshot"));
    }
  }

  if (ContainersAvailable(profile)) {
    for (const Container& container : GetContainers(profile)) {
      base::DictValue row = Row("k:" + container.id,
                                "New tab in " + container.name, "",
                                "container account");
      row.Set("color", Css(ContainerSkColor(container.color)));
      list.Append(std::move(row));
    }
  }
  return list;
}

int Number(const base::Value& value) {
  if (value.is_int()) {
    return value.GetInt();
  }
  int number = 0;
  if (value.is_string()) {
    base::StringToInt(value.GetString(), &number);
  }
  return number;
}

// The tab with session id `id`, in any window of the profile.
content::WebContents* TabWithId(Profile* profile, int id) {
  content::WebContents* found = nullptr;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* browser) {
        TabStripModel* model = browser->GetTabStripModel();
        for (int i = 0; i < model->count(); ++i) {
          content::WebContents* contents = model->GetWebContentsAt(i);
          if (sessions::SessionTabHelper::IdForTab(contents).id() == id) {
            found = contents;
            return false;
          }
        }
        return true;
      });
  return found;
}

void Open(BrowserWindowInterface* window, const GURL& url, bool here) {
  if (!url.is_valid() || url.SchemeIs("javascript")) {
    return;
  }
  window->OpenGURL(url, here ? WindowOpenDisposition::kCurrentTab
                             : WindowOpenDisposition::kNewForegroundTab);
}

void RunDeckCommand(BrowserWindowInterface* window, std::string_view name) {
  if (name == "workspace-new") {
    NewWorkspace(window);
  } else if (name == "workspace-next") {
    SwitchWorkspaceBy(window, 1);
  } else if (name == "workspace-previous") {
    SwitchWorkspaceBy(window, -1);
  } else if (name == "spaces") {
    ShowSpacesPage(window);
  } else if (name == "sleep-others") {
    SleepOtherTabs(window);
  } else if (name == "tile-columns") {
    TileWithKeys(window, TileLayout::kColumns);
  } else if (name == "tile-rows") {
    TileWithKeys(window, TileLayout::kRows);
  } else if (name == "tile-grid") {
    TileWithKeys(window, TileLayout::kGrid);
  } else if (name == "untile") {
    UntileAll(window);
  } else if (name == "put-away") {
    PutWindowTabsAway(window);
  } else if (name == "blocks") {
    Open(window, GURL(kPagesUrl), false);
  } else if (name == "health") {
    Open(window, GURL(std::string(kPagesUrl) + "health"), false);
  } else if (name == "notes") {
    Open(window, GURL(std::string(kPagesUrl) + "notes"), false);
  } else if (name == "reading") {
    Open(window, GURL(std::string(kPagesUrl) + "reading"), false);
  } else if (name == "feeds") {
    Open(window, GURL(std::string(kPagesUrl) + "feeds"), false);
  } else if (name == "read-later") {
    AddFrontTabToReadingList(window);
  }
}

}  // namespace

MastPaletteHandler::MastPaletteHandler() = default;

MastPaletteHandler::~MastPaletteHandler() = default;

void MastPaletteHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastPaletteHandler::RegisterMessages() {
  On("paletteShow", &MastPaletteHandler::HandleShow);
  On("paletteGet", &MastPaletteHandler::HandleGet);
  On("paletteRun", &MastPaletteHandler::HandleRun);
  On("paletteSearch", &MastPaletteHandler::HandleSearch);
  On("paletteClose", &MastPaletteHandler::HandleClose);
}

void MastPaletteHandler::OnJavascriptDisallowed() {
  tracker_.TryCancelAll();
  weak_factory_.InvalidateWeakPtrs();
}

BrowserWindowInterface* MastPaletteHandler::Window() {
  content::WebContents* contents = web_ui()->GetWebContents();
  if (BrowserWindowInterface* window = CommandPaletteWindowOf(contents)) {
    return window;
  }
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  return tab ? tab->GetBrowserWindowInterface() : nullptr;
}

void MastPaletteHandler::Send() {
  BrowserWindowInterface* window = Window();
  if (!window || !IsJavascriptAllowed()) {
    return;
  }
  Profile* profile = window->GetProfile();
  base::DictValue state;
  state.Set("name", kProductName);
  state.Set("private", profile->IsOffTheRecord());
  state.Set("workspace", WorkspaceOf(window));
  state.Set("tabs", Tabs(window));
  state.Set("workspaces", Workspaces(window));
  state.Set("closed", Closed(profile));
  state.Set("commands", Commands(window));
  CallJavascriptFunction("mastPalette", state);
}

void MastPaletteHandler::HandleShow(const base::ListValue& args) {
  if (BrowserWindowInterface* window = Window()) {
    ShowCommandPalette(window);
  }
}

void MastPaletteHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  Send();
}

// args: [kind, id, extra]. Kinds: "tab", "tab-close", "tab-sleep",
// "workspace", "closed", "command", "open" (id: the address; extra: true to
// open it in this tab), "go" (id: what was typed).
void MastPaletteHandler::HandleRun(const base::ListValue& args) {
  BrowserWindowInterface* window = Window();
  if (!window || args.size() < 2 || !args[0].is_string()) {
    return;
  }
  Profile* profile = window->GetProfile();
  const std::string& kind = args[0].GetString();

  // The two that leave the palette open: the list is still what is wanted.
  if (kind == "tab-close" || kind == "tab-sleep") {
    if (content::WebContents* contents = TabWithId(profile, Number(args[1]))) {
      if (kind == "tab-sleep") {
        SleepTab(contents);
      } else {
        contents->Close();
      }
    }
    // Closing a tab finishes a moment later; the page asks again.
    Send();
    return;
  }

  // Everything else acts on the window, so the palette goes first: focus is
  // back in the window before a tab or a dialog takes it.
  CloseCommandPalette(window);

  if (kind == "tab") {
    ShowTab(window, Number(args[1]));
  } else if (kind == "workspace" && args[1].is_string()) {
    SwitchToWorkspace(window, args[1].GetString());
  } else if (kind == "closed") {
    if (sessions::TabRestoreService* service =
            TabRestoreServiceFactory::GetForProfile(profile)) {
      service->RestoreEntryById(
          BrowserLiveTabContext::From(window),
          SessionID::FromSerializedValue(Number(args[1])),
          WindowOpenDisposition::kUnknown);
    }
  } else if (kind == "command" && args[1].is_string()) {
    const std::string& id = args[1].GetString();
    int command = 0;
    if (id.starts_with("c:") &&
        base::StringToInt(std::string_view(id).substr(2), &command)) {
      // Only the ones on the list, and only while they can run.
      for (const Command& known : kCommands) {
        if (known.id == command && chrome::IsCommandEnabled(window, command)) {
          chrome::ExecuteCommand(window, command);
          break;
        }
      }
    } else if (id.starts_with("d:")) {
      RunDeckCommand(window, std::string_view(id).substr(2));
    } else if (id.starts_with("k:")) {
      OpenTabInContainer(window, id.substr(2), GURL());
    }
  } else if (kind == "open" && args[1].is_string()) {
    const bool here = args.size() > 2 && args[2].is_bool() && args[2].GetBool();
    Open(window, GURL(args[1].GetString()), here);
  } else if (kind == "go" && args[1].is_string()) {
    // What the address bar would do with these words: an address, or a
    // search with the search engine that is set.
    AutocompleteMatch match;
    AutocompleteClassifierFactory::GetForProfile(profile)->Classify(
        base::UTF8ToUTF16(args[1].GetString()), false, false,
        metrics::OmniboxEventProto::INVALID_SPEC, &match, nullptr);
    content::WebContents* active =
        window->GetTabStripModel()->GetActiveWebContents();
    Open(window, match.destination_url, IsEmptyTab(active));
  }
}

// args: [text, number]. Answers "mastPaletteFound(number, {bookmarks,
// history})".
void MastPaletteHandler::HandleSearch(const base::ListValue& args) {
  BrowserWindowInterface* window = Window();
  if (!window || args.size() < 2 || !args[0].is_string()) {
    return;
  }
  AllowJavascript();
  Profile* profile = window->GetProfile();
  const std::u16string text = base::UTF8ToUTF16(args[0].GetString());
  const int asked = Number(args[1]);
  tracker_.TryCancelAll();

  base::ListValue bookmarks;
  bookmarks::BookmarkModel* model =
      BookmarkModelFactory::GetForBrowserContext(profile);
  if (model && model->loaded() && !text.empty()) {
    for (const bookmarks::TitledUrlMatch& match : model->GetBookmarksMatching(
             text, kMostBookmarks, query_parser::MatchingAlgorithm::DEFAULT)) {
      if (!match.node) {
        continue;
      }
      bookmarks.Append(
          base::DictValue()
              .Set("title",
                   base::UTF16ToUTF8(match.node->GetTitledUrlNodeTitle()))
              .Set("url", match.node->GetTitledUrlNodeUrl().spec()));
    }
  }

  history::HistoryService* history = HistoryServiceFactory::GetForProfile(
      profile, ServiceAccessType::EXPLICIT_ACCESS);
  if (!history || text.empty()) {
    OnHistory(asked, std::move(bookmarks), history::QueryResults());
    return;
  }
  history::QueryOptions options;
  options.max_count = kMostHistory;
  options.duplicate_policy = history::QueryOptions::REMOVE_ALL_DUPLICATES;
  history->QueryHistory(
      text, options,
      base::BindOnce(&MastPaletteHandler::OnHistory,
                     weak_factory_.GetWeakPtr(), asked, std::move(bookmarks)),
      &tracker_);
}

void MastPaletteHandler::OnHistory(int asked,
                                   base::ListValue bookmarks,
                                   history::QueryResults results) {
  if (!IsJavascriptAllowed()) {
    return;
  }
  base::ListValue history;
  for (const history::URLResult& result : results) {
    history.Append(base::DictValue()
                       .Set("title", base::UTF16ToUTF8(result.title()))
                       .Set("url", result.url().spec()));
  }
  CallJavascriptFunction("mastPaletteFound", base::Value(asked),
                         base::DictValue()
                             .Set("bookmarks", std::move(bookmarks))
                             .Set("history", std::move(history)));
}

void MastPaletteHandler::HandleClose(const base::ListValue& args) {
  if (BrowserWindowInterface* window = Window()) {
    CloseCommandPalette(window);
  }
}

}  // namespace mast
