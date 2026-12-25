// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_put_away.h"

#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/token.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_tabrestore.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/webui_url_constants.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/sessions/core/serialized_navigation_entry.h"
#include "components/sessions/core/serialized_user_agent_override.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/mhtml_generation_params.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/mast_blocks.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_workspaces.h"
#include "mast/common/mast_product.h"
#include "net/base/filename_util.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"
#include "url/url_constants.h"

namespace mast {

namespace {

constexpr base::FilePath::CharType kCopiesFolder[] =
    FILE_PATH_LITERAL("Mast Put Away");

// A page worth keeping: a web page or a file. Not one of the browser's own.
bool Keeps(const GURL& url) {
  return url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile();
}

// A tab with nothing in it: it closes with the rest and isn't listed.
bool IsEmptyTab(const GURL& url) {
  return url.is_empty() || url.IsAboutBlank() ||
         url == GURL(chrome::kChromeUINewTabURL) ||
         url == GURL(chrome::kChromeUINewTabPageURL) ||
         url == GURL(std::string(kPagesUrl) + "start") ||
         url == GURL(std::string(kOldPagesUrl) + "start");
}

base::FilePath CopiesFolder(Profile* profile) {
  return profile->GetPath().Append(kCopiesFolder);
}

base::FilePath GroupFolder(Profile* profile, const std::string& group) {
  return CopiesFolder(profile).AppendASCII(group);
}

// A group's id is 32 hex digits and nothing else: it names a folder.
bool IsGroupId(const std::string& id) {
  if (id.size() != 32) {
    return false;
  }
  for (char c : id) {
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

void DeleteLater(const base::FilePath& path, bool folder) {
  base::ThreadPool::PostTask(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT},
      folder ? base::GetDeletePathRecursivelyCallback(path)
             : base::GetDeleteFileCallback(path));
}

void CloseTab(base::WeakPtr<tabs::TabInterface> tab) {
  if (!tab) {
    return;
  }
  BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
  TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
  if (!model) {
    return;
  }
  const int index = model->GetIndexOfTab(tab.get());
  if (index != TabStripModel::kNoTab) {
    // Into the closed tabs too, so Ctrl+Shift+T undoes it.
    model->CloseWebContentsAt(index,
                              TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
  }
}

// The dictionary of tab `n` in group `group` of `list`, or null.
base::DictValue* FindTab(base::ListValue& list,
                         const std::string& group,
                         int n) {
  for (base::Value& value : list) {
    base::DictValue* dict = value.GetIfDict();
    const std::string* id = dict ? dict->FindString("id") : nullptr;
    if (!id || *id != group) {
      continue;
    }
    base::ListValue* tabs = dict->FindList("tabs");
    if (!tabs) {
      return nullptr;
    }
    for (base::Value& tab : *tabs) {
      base::DictValue* tab_dict = tab.GetIfDict();
      if (tab_dict && tab_dict->FindInt("n").value_or(-1) == n) {
        return tab_dict;
      }
    }
    return nullptr;
  }
  return nullptr;
}

// --- Offline copies --------------------------------------------------------

void CopyDone(base::WeakPtr<Profile> profile,
              const std::string& group,
              int n,
              const std::string& file,
              base::WeakPtr<tabs::TabInterface> tab,
              int64_t size) {
  if (profile && size > 0) {
    ScopedListPrefUpdate update(profile->GetPrefs(), kPutAwayPref);
    // Still on the list? It may have been opened again meanwhile.
    if (base::DictValue* dict = FindTab(update.Get(), group, n)) {
      dict->Set("copy", file);
    } else {
      DeleteLater(GroupFolder(profile.get(), group).AppendASCII(file),
                  /*folder=*/false);
    }
  }
  CloseTab(tab);
}

void CopyWhenFolderIsThere(base::WeakPtr<Profile> profile,
                           const std::string& group,
                           int n,
                           base::WeakPtr<tabs::TabInterface> tab,
                           bool made) {
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!made || !profile || !contents) {
    CloseTab(tab);
    return;
  }
  const std::string file = base::NumberToString(n) + ".mhtml";
  contents->GenerateMHTML(
      content::MHTMLGenerationParams(
          GroupFolder(profile.get(), group).AppendASCII(file)),
      base::BindOnce(&CopyDone, profile, group, n, file, tab));
}

// Keeps a copy of the tab's page, then closes the tab.
void CopyThenClose(Profile* profile,
                   const std::string& group,
                   int n,
                   base::WeakPtr<tabs::TabInterface> tab) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](const base::FilePath& folder) {
            return base::CreateDirectory(folder);
          },
          GroupFolder(profile, group)),
      base::BindOnce(&CopyWhenFolderIsThere, profile->GetWeakPtr(), group, n,
                     tab));
  // A page that never answers closes all the same.
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce(&CloseTab, tab), base::Seconds(20));
}

bool CanCopy(Profile* profile, content::WebContents* contents) {
  if (!contents->GetVisibleURL().SchemeIsHTTPOrHTTPS() ||
      contents->WasDiscarded() || contents->IsLoading()) {
    return false;
  }
  // A blocked site shows the block page: nothing of the site to copy.
  if (MastBlocks::Get().IsBlocked(contents->GetVisibleURL())) {
    return false;
  }
  const std::optional<Container> container =
      FindContainer(profile, ContainerIdOf(contents));
  return !container || !container->temporary();
}

// --- Putting away ----------------------------------------------------------

// Lists `going` as one group and closes them, `empty` with them. If that
// would leave the window with no tab, the list is shown first: a window
// can't be empty.
int PutAway(BrowserWindowInterface* browser,
            const std::vector<base::WeakPtr<tabs::TabInterface>>& going,
            const std::vector<base::WeakPtr<tabs::TabInterface>>& empty,
            bool show_list) {
  Profile* profile = browser->GetProfile();
  const std::string id = base::Token::CreateRandom().ToString();
  base::DictValue group;
  group.Set("id", id);
  group.Set("when", base::Time::Now().InMillisecondsFSinceUnixEpoch());
  if (const std::optional<Workspace> workspace =
          FindWorkspace(profile, WorkspaceOf(browser))) {
    group.Set("workspace", workspace->name);
  }
  base::ListValue listed;
  int n = 0;
  for (const base::WeakPtr<tabs::TabInterface>& tab : going) {
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) {
      continue;
    }
    base::DictValue dict;
    dict.Set("n", n++);
    dict.Set("url", contents->GetVisibleURL().spec());
    dict.Set("title", base::UTF16ToUTF8(contents->GetTitle()));
    const std::string container = ContainerIdOf(contents);
    if (!container.empty()) {
      dict.Set("container", container);
    }
    listed.Append(std::move(dict));
  }
  if (listed.empty()) {
    return 0;
  }
  const int count = static_cast<int>(listed.size());
  group.Set("tabs", std::move(listed));
  {
    ScopedListPrefUpdate update(profile->GetPrefs(), kPutAwayPref);
    update->Insert(update->begin(), base::Value(std::move(group)));
  }

  TabStripModel* model = browser->GetTabStripModel();
  const int closing = static_cast<int>(going.size() + empty.size());
  if (show_list || model->count() <= closing) {
    ShowSpacesPage(browser, "away");
  }
  const bool copies = profile->GetPrefs()->GetBoolean(kPutAwayCopiesPref);
  n = 0;
  for (const base::WeakPtr<tabs::TabInterface>& tab : going) {
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) {
      continue;
    }
    if (copies && CanCopy(profile, contents)) {
      CopyThenClose(profile, id, n, tab);
    } else {
      CloseTab(tab);
    }
    ++n;
  }
  for (const base::WeakPtr<tabs::TabInterface>& tab : empty) {
    CloseTab(tab);
  }
  return count;
}

// --- Opening again ---------------------------------------------------------

struct Listed {
  GURL url;
  std::u16string title;
  std::string container;
};

// A tab that is there but not loaded: it loads when it is first looked at,
// the way tabs come back after a restart.
void AddAsleep(BrowserWindowInterface* browser, const Listed& listed) {
  sessions::SerializedNavigationEntry entry;
  entry.set_index(0);
  entry.set_virtual_url(listed.url);
  entry.set_original_request_url(listed.url);
  entry.set_title(listed.title);
  entry.set_transition_type(ui::PAGE_TRANSITION_AUTO_BOOKMARK);
  entry.set_timestamp(base::Time::Now());
  const std::vector<sessions::SerializedNavigationEntry> navigations = {entry};
  std::map<std::string, std::string> extra_data;
  if (!listed.container.empty()) {
    extra_data[kContainerExtraDataKey] = listed.container;
  }
  chrome::AddRestoredTab(
      browser, navigations, browser->GetTabStripModel()->count(),
      /*selected_navigation=*/0, /*extension_app_id=*/std::string(),
      /*group=*/std::nullopt, /*select=*/false, /*pin=*/false,
      base::TimeTicks(), base::Time(), /*storage_namespace=*/nullptr,
      sessions::SerializedUserAgentOverride(), extra_data,
      /*from_session_restore=*/false, /*is_active_browser=*/std::nullopt);
}

std::optional<Listed> Read(Profile* profile, const base::DictValue& dict) {
  const std::string* url = dict.FindString("url");
  const GURL gurl(url ? *url : std::string());
  if (!gurl.is_valid() || !Keeps(gurl)) {
    return std::nullopt;
  }
  Listed listed;
  listed.url = gurl;
  if (const std::string* title = dict.FindString("title")) {
    listed.title = base::UTF8ToUTF16(*title);
  }
  // A container deleted since: the tab opens plain.
  const std::string* container = dict.FindString("container");
  if (container && FindContainer(profile, *container)) {
    listed.container = *container;
  }
  return listed;
}

// Takes tab `n` of `group` (`n` < 0: all of it) off the stored list, deletes
// its offline copy, and returns what was listed, in order.
std::vector<Listed> Take(Profile* profile, const std::string& group, int n) {
  std::vector<Listed> taken;
  if (!IsGroupId(group)) {
    return taken;
  }
  ScopedListPrefUpdate update(profile->GetPrefs(), kPutAwayPref);
  base::ListValue& list = update.Get();
  for (auto it = list.begin(); it != list.end(); ++it) {
    base::DictValue* dict = it->GetIfDict();
    const std::string* id = dict ? dict->FindString("id") : nullptr;
    if (!id || *id != group) {
      continue;
    }
    base::ListValue* tabs = dict->FindList("tabs");
    if (tabs) {
      for (auto tab = tabs->begin(); tab != tabs->end();) {
        const base::DictValue* tab_dict = tab->GetIfDict();
        if (!tab_dict ||
            (n >= 0 && tab_dict->FindInt("n").value_or(-1) != n)) {
          ++tab;
          continue;
        }
        if (std::optional<Listed> listed = Read(profile, *tab_dict)) {
          taken.push_back(std::move(*listed));
        }
        if (const std::string* copy = tab_dict->FindString("copy")) {
          if (n >= 0) {
            DeleteLater(GroupFolder(profile, group).AppendASCII(*copy),
                        /*folder=*/false);
          }
        }
        tab = tabs->erase(tab);
      }
    }
    if (!tabs || tabs->empty()) {
      list.erase(it);
      // Its folder too, with any copy still being written.
      DeleteLater(GroupFolder(profile, group), /*folder=*/true);
    }
    break;
  }
  return taken;
}

// "Put away" on a tab's menu.
class PutAwayMenu : public ui::SimpleMenuModel,
                    public ui::SimpleMenuModel::Delegate {
 public:
  enum Command { kThisTab = 1, kWindow = 2, kShow = 3 };

  PutAwayMenu(BrowserWindowInterface* browser, tabs::TabInterface* tab)
      : ui::SimpleMenuModel(this),
        browser_(browser),
        tab_(tab ? tab->GetWeakPtr() : nullptr) {
    AddItem(kThisTab, u"This tab");
    AddItem(kWindow, u"This window\u2019s tabs");
    AddSeparator(ui::NORMAL_SEPARATOR);
    AddItem(kShow, u"Show the tabs put away\u2026");
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command_id) const override {
    if (command_id == kThisTab) {
      content::WebContents* contents = tab_ ? tab_->GetContents() : nullptr;
      return contents && Keeps(contents->GetVisibleURL());
    }
    if (command_id == kWindow) {
      return PutAwayCount(browser_) > 0;
    }
    return true;
  }

  void ExecuteCommand(int command_id, int event_flags) override {
    // Once the menu has closed: these close the tab it was opened on.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PutAwayMenu::Run, command_id,
                                  browser_->GetWeakPtr(), tab_));
  }

 private:
  static void Run(int command_id,
                  base::WeakPtr<BrowserWindowInterface> browser,
                  base::WeakPtr<tabs::TabInterface> tab) {
    if (!browser) {
      return;
    }
    switch (command_id) {
      case kThisTab:
        PutTabAway(tab.get());
        break;
      case kWindow:
        PutWindowTabsAway(browser.get());
        break;
      case kShow:
        ShowSpacesPage(browser.get(), "away");
        break;
    }
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  base::WeakPtr<tabs::TabInterface> tab_;
};

}  // namespace

bool PutAwayAvailable(Profile* profile) {
  return profile && !profile->IsOffTheRecord() &&
         profile->GetPrefs()->FindPreference(kPutAwayPref);
}

int PutAwayCount(BrowserWindowInterface* browser) {
  if (!browser || !PutAwayAvailable(browser->GetProfile())) {
    return 0;
  }
  TabStripModel* model = browser->GetTabStripModel();
  int count = 0;
  for (int i = 0; i < model->count(); ++i) {
    content::WebContents* contents = model->GetWebContentsAt(i);
    if (contents && !model->IsTabPinned(i) &&
        Keeps(contents->GetVisibleURL())) {
      ++count;
    }
  }
  return count;
}

int PutWindowTabsAway(BrowserWindowInterface* browser, bool show_list) {
  if (!browser || !PutAwayAvailable(browser->GetProfile())) {
    return 0;
  }
  TabStripModel* model = browser->GetTabStripModel();
  std::vector<base::WeakPtr<tabs::TabInterface>> going;
  std::vector<base::WeakPtr<tabs::TabInterface>> empty;
  for (int i = 0; i < model->count(); ++i) {
    tabs::TabInterface* tab = model->GetTabAtIndex(i);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents || model->IsTabPinned(i)) {
      continue;
    }
    const GURL url = contents->GetVisibleURL();
    if (Keeps(url)) {
      going.push_back(tab->GetWeakPtr());
    } else if (IsEmptyTab(url)) {
      empty.push_back(tab->GetWeakPtr());
    }
  }
  if (going.empty()) {
    return 0;
  }
  return PutAway(browser, going, empty, show_list);
}

bool PutTabAway(tabs::TabInterface* tab) {
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  BrowserWindowInterface* browser =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!contents || !browser || !PutAwayAvailable(browser->GetProfile()) ||
      !Keeps(contents->GetVisibleURL())) {
    return false;
  }
  return PutAway(browser, {tab->GetWeakPtr()}, {}, /*show_list=*/false) > 0;
}

base::ListValue PutAwayList(Profile* profile) {
  if (!PutAwayAvailable(profile)) {
    return base::ListValue();
  }
  return profile->GetPrefs()->GetList(kPutAwayPref).Clone();
}

void OpenPutAway(BrowserWindowInterface* browser,
                 const std::string& group,
                 int n,
                 bool foreground) {
  if (!browser || !PutAwayAvailable(browser->GetProfile())) {
    return;
  }
  const std::vector<Listed> taken = Take(browser->GetProfile(), group, n);
  for (const Listed& listed : taken) {
    if (n >= 0) {
      OpenTabInContainer(browser, listed.container, listed.url, -1,
                         foreground);
    } else {
      AddAsleep(browser, listed);
    }
  }
}

void ForgetPutAway(Profile* profile, const std::string& group, int n) {
  if (PutAwayAvailable(profile)) {
    Take(profile, group, n);
  }
}

void OpenPutAwayCopy(BrowserWindowInterface* browser,
                     const std::string& group,
                     int n) {
  Profile* profile = browser ? browser->GetProfile() : nullptr;
  if (!PutAwayAvailable(profile) || !IsGroupId(group)) {
    return;
  }
  base::ListValue list = profile->GetPrefs()->GetList(kPutAwayPref).Clone();
  const base::DictValue* dict = FindTab(list, group, n);
  const std::string* copy = dict ? dict->FindString("copy") : nullptr;
  // The name is one Mast wrote itself: "<n>.mhtml".
  if (!copy || *copy != base::NumberToString(n) + ".mhtml") {
    return;
  }
  // A copy is no way around a block: a site blocked now opens as itself,
  // and so shows the block page.
  const std::string* address = dict->FindString("url");
  const GURL url(address ? *address : std::string());
  if (url.is_valid() && MastBlocks::Get().IsBlocked(url)) {
    OpenTabInContainer(browser, std::string(), url);
    return;
  }
  OpenTabInContainer(
      browser, std::string(),
      net::FilePathToFileURL(GroupFolder(profile, group).AppendASCII(*copy)));
}

std::unique_ptr<ui::SimpleMenuModel> PutAwayMenuForTab(
    BrowserWindowInterface* browser,
    tabs::TabHandle tab) {
  if (!browser || !PutAwayAvailable(browser->GetProfile())) {
    return nullptr;
  }
  return std::make_unique<PutAwayMenu>(browser, tab.Get());
}

}  // namespace mast
