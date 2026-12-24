// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_workspaces.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <variant>

#include "base/auto_reset.h"
#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/scoped_observation.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/lifetime/application_lifetime_desktop.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_collection.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/sessions/core/session_command.h"
#include "components/sessions/core/session_service_commands.h"
#include "components/tabs/public/split_tab_collection.h"
#include "components/tabs/public/tab_group_tab_collection.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_tiles.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/accelerator_manager.h"
#include "ui/base/base_window.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"

namespace mast {

namespace {

constexpr size_t kIdLength = 8;
constexpr size_t kMaxWorkspaces = 24;
// How long a deleted workspace can be brought back.
constexpr base::TimeDelta kUndoTime = base::Seconds(30);

bool IsWorkspaceId(std::string_view id) {
  return id.size() == kIdLength &&
         std::ranges::all_of(id, [](char c) { return c >= 'a' && c <= 'z'; });
}

int ClampColor(int color) {
  return std::clamp(color, 0, static_cast<int>(kContainerColors.size()) - 1);
}

bool Usable(Profile* profile) {
  return profile && !profile->IsOffTheRecord() &&
         profile->GetPrefs()->FindPreference(kWorkspacesPref);
}

std::optional<Workspace> FromValue(const base::Value& value) {
  const base::DictValue* dict = value.GetIfDict();
  if (!dict) {
    return std::nullopt;
  }
  const std::string* id = dict->FindString("id");
  const std::string* name = dict->FindString("name");
  if (!id || !name || !IsWorkspaceId(*id)) {
    return std::nullopt;
  }
  Workspace workspace;
  workspace.id = *id;
  workspace.name = *name;
  if (const std::string* icon = dict->FindString("icon")) {
    workspace.icon = *icon;
  }
  workspace.color = ClampColor(dict->FindInt("color").value_or(0));
  return workspace;
}

base::DictValue ToValue(const Workspace& workspace) {
  return base::DictValue()
      .Set("id", workspace.id)
      .Set("name", workspace.name)
      .Set("icon", workspace.icon)
      .Set("color", workspace.color);
}

base::RepeatingClosureList& Changed() {
  static base::NoDestructor<base::RepeatingClosureList> list;
  return *list;
}

void SaveList(Profile* profile, const std::vector<Workspace>& workspaces) {
  base::ListValue list;
  for (const Workspace& workspace : workspaces) {
    list.Append(ToValue(workspace));
  }
  profile->GetPrefs()->SetList(kWorkspacesPref, std::move(list));
  Changed().Notify();
}

std::string NewId(const std::vector<Workspace>& taken) {
  for (;;) {
    std::string id;
    for (size_t i = 0; i < kIdLength; ++i) {
      id.push_back(static_cast<char>('a' + base::RandIntInclusive(0, 25)));
    }
    if (std::ranges::none_of(taken,
                             [&](const Workspace& w) { return w.id == id; })) {
      return id;
    }
  }
}

bool IsNormal(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
         !browser->IsDeleteScheduled();
}

bool IsOnScreen(BrowserWindowInterface* browser) {
  return IsNormal(browser) && browser->GetWindow() &&
         browser->GetWindow()->IsVisible();
}

class WorkspaceState;
std::map<Profile*, std::unique_ptr<WorkspaceState>>& AllStates();

// One per profile: which window is which workspace's, and what keeps exactly
// one workspace in front. Made on first use; gone when the profile says it is
// about to go, which is while its list of windows is still there to stop
// watching.
class WorkspaceState : public BrowserCollectionObserver, public ProfileObserver {
 public:
  static WorkspaceState* Get(Profile* profile) {
    if (!Usable(profile)) {
      return nullptr;
    }
    std::unique_ptr<WorkspaceState>& state = AllStates()[profile];
    if (!state) {
      state = std::make_unique<WorkspaceState>(profile);
    }
    return state.get();
  }

  explicit WorkspaceState(Profile* profile) : profile_(profile) {
    profile_observation_.Observe(profile);
    observation_.Observe(ProfileBrowserCollection::GetForProfile(profile));
    closing_all_ = chrome::AddClosingAllBrowsersCallback(base::BindRepeating(
        &WorkspaceState::OnClosingAll, weak_factory_.GetWeakPtr()));
  }
  WorkspaceState(const WorkspaceState&) = delete;
  WorkspaceState& operator=(const WorkspaceState&) = delete;
  ~WorkspaceState() override = default;

  Profile* profile() { return profile_; }

  std::string IdOf(BrowserWindowInterface* browser) const {
    const auto it = windows_.find(browser);
    return it == windows_.end() ? std::string() : it->second;
  }

  BrowserWindowInterface* WindowOf(std::string_view id) const {
    for (const auto& [browser, workspace] : windows_) {
      if (workspace == id && IsNormal(browser)) {
        return browser;
      }
    }
    return nullptr;
  }

  // `id` empty: `browser` becomes an ordinary window.
  void SetWindow(BrowserWindowInterface* browser, const std::string& id) {
    if (id.empty()) {
      windows_.erase(browser);
    } else {
      windows_[browser] = id;
    }
    if (SessionService* session =
            SessionServiceFactory::GetForProfileIfExisting(profile_)) {
      session->AddWindowExtraData(browser->GetSessionID(),
                                  kWorkspaceExtraDataKey, id);
    }
    Changed().Notify();
  }

  // The window is about to be closed by Mast itself, tabs and all.
  void LetClose(BrowserWindowInterface* browser) { closing_.insert(browser); }
  bool MayClose(BrowserWindowInterface* browser) const {
    return closing_.contains(browser);
  }

  bool exiting() const {
    return exiting_ || browser_shutdown::IsTryingToQuit() ||
           browser_shutdown::HasShutdownStarted();
  }

  // Set while Mast shows and hides windows itself, so the windows coming to
  // the front aren't read as the user switching.
  bool switching = false;

  // The last workspace deleted, for undo: off the list, its window parked
  // (and still its window here) until the time is up.
  std::optional<Workspace> deleted;
  size_t deleted_index = 0;
  base::OneShotTimer deleted_timer;

  // No more undo: the deleted workspace's window closes like any window, so
  // its tabs are in "recently closed" from here on.
  void FinishDelete() {
    deleted_timer.Stop();
    if (!deleted) {
      return;
    }
    BrowserWindowInterface* window = WindowOf(deleted->id);
    deleted.reset();
    if (window) {
      LetClose(window);
      window->GetWindow()->Close();
    }
  }

  int OnScreenCount(BrowserWindowInterface* except = nullptr) {
    int count = 0;
    ProfileBrowserCollection::GetForProfile(profile_)->ForEach(
        [&](BrowserWindowInterface* browser) {
          if (browser != except && IsOnScreen(browser)) {
            ++count;
          }
          return true;
        });
    return count;
  }

  bool HasParkedWindows(BrowserWindowInterface* except = nullptr) const {
    for (const auto& [browser, workspace] : windows_) {
      if (browser != except && IsNormal(browser) && !IsOnScreen(browser)) {
        return true;
      }
    }
    return false;
  }

  void SetActive(const std::string& id) {
    profile_->GetPrefs()->SetString(kActiveWorkspacePref, id);
    Changed().Notify();
  }

  // Shows `target` (a workspace's window) and parks the workspace window that
  // was in front. `place` is the window whose place it takes, if any.
  void BringToFront(BrowserWindowInterface* target,
                    BrowserWindowInterface* place) {
    const std::string id = IdOf(target);
    if (id.empty()) {
      return;
    }
    BrowserWindowInterface* previous = WindowOf(ActiveWorkspace(profile_));
    base::AutoReset<bool> guard(&switching, true);
    ui::BaseWindow* window = target->GetWindow();
    if (place && place != target && place->GetWindow()) {
      ui::BaseWindow* from = place->GetWindow();
      if (!from->IsFullscreen()) {
        window->SetBounds(from->GetRestoredBounds());
      }
      if (from->IsMaximized()) {
        window->Maximize();
      }
    }
    SetActive(id);
    window->Show();
    window->Activate();
    if (previous && previous != target && IsOnScreen(previous)) {
      previous->GetWindow()->Hide();
    }
  }

  // BrowserCollectionObserver:
  void OnBrowserActivated(BrowserWindowInterface* browser) override {
    // A parked workspace's window came to the front by some other road (a tab
    // picked in tab search, a restored window): that is a switch too.
    const std::string id = IdOf(browser);
    if (switching || id.empty() || id == ActiveWorkspace(profile_)) {
      return;
    }
    BrowserWindowInterface* previous = WindowOf(ActiveWorkspace(profile_));
    SetActive(id);
    if (previous && previous != browser && IsOnScreen(previous)) {
      base::AutoReset<bool> guard(&switching, true);
      previous->GetWindow()->Hide();
    }
  }

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override {
    AllStates().erase(profile);  // deletes this
  }

  void OnBrowserClosed(BrowserWindowInterface* browser) override {
    const std::string id = IdOf(browser);
    windows_.erase(browser);
    closing_.erase(browser);
    if (exiting()) {
      return;
    }
    // Later: other windows may be closing in the same breath.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&WorkspaceState::AfterClose,
                                  weak_factory_.GetWeakPtr(), id));
  }

 private:
  // A window closed (its last tab was closed, or Mast closed it). Never leave
  // Mast running with only parked windows: bring a workspace to the front.
  void AfterClose(const std::string& closed) {
    if (exiting()) {
      return;
    }
    if (!closed.empty() && closed == ActiveWorkspace(profile_)) {
      SetActive(std::string());
    }
    if (OnScreenCount() > 0 || !HasParkedWindows()) {
      return;
    }
    for (const Workspace& workspace : GetWorkspaces(profile_)) {
      if (BrowserWindowInterface* window = WindowOf(workspace.id)) {
        BringToFront(window, nullptr);
        return;
      }
    }
    // Only a deleted workspace's window is left, waiting out its undo.
    FinishDelete();
  }

  void OnClosingAll(bool closing) { exiting_ = closing; }

  const raw_ptr<Profile> profile_;
  std::map<BrowserWindowInterface*, std::string> windows_;
  std::set<BrowserWindowInterface*> closing_;
  bool exiting_ = false;
  base::CallbackListSubscription closing_all_;
  base::ScopedObservation<BrowserCollection, BrowserCollectionObserver>
      observation_{this};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  base::WeakPtrFactory<WorkspaceState> weak_factory_{this};
};

std::map<Profile*, std::unique_ptr<WorkspaceState>>& AllStates() {
  static base::NoDestructor<std::map<Profile*, std::unique_ptr<WorkspaceState>>>
      all;
  return *all;
}

// A new window for workspace `id`, not shown yet. `with_new_tab`: it opens on
// the new tab page (a window made to receive moved tabs doesn't).
BrowserWindowInterface* MakeWindow(WorkspaceState* state,
                                   const std::string& id,
                                   BrowserWindowInterface* place,
                                   bool with_new_tab) {
  Profile* profile = state->profile();
  if (GetBrowserWindowCreationStatusForProfile(*profile) !=
      BrowserWindowInterface::CreationStatus::kOk) {
    return nullptr;
  }
  BrowserWindowCreateParams params(BrowserWindowInterface::TYPE_NORMAL, profile,
                                   /*from_user_gesture=*/true);
  params.should_trigger_session_restore = false;
  if (place && place->GetWindow()) {
    params.initial_bounds = place->GetWindow()->GetRestoredBounds();
  }
  BrowserWindowInterface* browser = CreateBrowserWindow(std::move(params));
  if (!browser) {
    return nullptr;
  }
  state->SetWindow(browser, id);
  if (with_new_tab && browser->GetTabStripModel()->empty()) {
    chrome::AddTabAt(browser, GURL(), -1, true);
  }
  return browser;
}

// The window whose place a switch from `from` takes: `from` itself if it is a
// workspace's window, otherwise the active workspace's.
BrowserWindowInterface* PlaceFor(WorkspaceState* state,
                                 BrowserWindowInterface* from) {
  if (from && !state->IdOf(from).empty()) {
    return from;
  }
  BrowserWindowInterface* active =
      state->WindowOf(ActiveWorkspace(state->profile()));
  return IsOnScreen(active) ? active : from;
}

// After chrome::MoveTabsToExistingWindow (browser_commands.cc), without
// showing the window the tabs go to.
void MoveTabsQuietly(BrowserWindowInterface* source,
                     BrowserWindowInterface* target,
                     const std::vector<int>& tab_indices) {
  if (tab_indices.empty() || source == target) {
    return;
  }
  TabStripModel* source_model = source->GetTabStripModel();
  TabStripModel* target_model = target->GetTabStripModel();
  const tabs::TabInterface* active_tab =
      std::ranges::contains(tab_indices, source_model->active_index())
          ? source_model->GetActiveTab()
          : source_model->GetTabAtIndex(tab_indices[0]);
  for (auto& tab_or_collection :
       source_model->DetachTabsAndCollectionsForInsertion(tab_indices)) {
    if (auto* tab =
            std::get_if<std::unique_ptr<DetachedTab>>(&tab_or_collection)) {
      const bool active = active_tab == tab->get()->tab.get();
      const bool pinned = tab->get()->was_pinned_at_time_of_removal;
      const int add_types = (active ? AddTabTypes::ADD_ACTIVE : 0) |
                            (pinned ? AddTabTypes::ADD_PINNED : 0);
      target_model->InsertDetachedTabAt(target_model->count(),
                                        std::move(tab->get()->tab), add_types);
    } else if (auto* collection =
                   std::get_if<std::unique_ptr<DetachedTabCollection>>(
                       &tab_or_collection)) {
      if (std::holds_alternative<std::unique_ptr<tabs::TabGroupTabCollection>>(
              collection->get()->collection_)) {
        target_model->InsertDetachedTabGroupAt(std::move(*collection),
                                               target_model->count());
      } else {
        const bool pinned = collection->get()->pinned_;
        target_model->InsertDetachedSplitTabAt(
            std::move(*collection),
            pinned ? target_model->IndexOfFirstNonPinnedTab()
                   : target_model->count(),
            pinned);
      }
    }
  }
}

std::u16string Label(const Workspace& workspace) {
  return base::UTF8ToUTF16(workspace.icon.empty()
                               ? workspace.name
                               : workspace.icon + "  " + workspace.name);
}

// One menu for both places: the switcher (new tab button) and "Move to
// workspace" (a tab). Rows are the workspaces by position when it was built.
class WorkspaceMenu : public ui::SimpleMenuModel,
                      public ui::SimpleMenuModel::Delegate {
 public:
  enum Command { kNew = 1000, kManage = 1001, kUndo = 1002 };

  // The switcher.
  explicit WorkspaceMenu(BrowserWindowInterface* browser)
      : ui::SimpleMenuModel(this), browser_(browser) {
    Build();
    if (const std::optional<Workspace> deleted =
            DeletedWorkspace(browser->GetProfile())) {
      AddItem(kUndo, u"Bring back " + Label(*deleted));
    }
    AddItem(kManage, u"Manage workspaces…");
  }

  // "Move to workspace", for `tabs`.
  WorkspaceMenu(BrowserWindowInterface* browser,
                std::vector<tabs::TabHandle> tabs)
      : ui::SimpleMenuModel(this),
        browser_(browser),
        tabs_(std::move(tabs)),
        for_tabs_(true) {
    Build();
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command_id) const override {
    if (command_id >= 0 &&
        static_cast<size_t>(command_id) < workspaces_.size()) {
      // Where you already are.
      return workspaces_[command_id].id != here_;
    }
    if (command_id == kNew) {
      return workspaces_.size() < kMaxWorkspaces;
    }
    return true;
  }

  void ExecuteCommand(int command_id, int event_flags) override {
    if (command_id == kManage) {
      ShowSpacesPage(browser_);
      return;
    }
    if (command_id == kUndo) {
      Profile* profile = browser_->GetProfile();
      if (const std::optional<Workspace> deleted = DeletedWorkspace(profile);
          deleted && UndoDeleteWorkspace(profile)) {
        SwitchToWorkspace(browser_, deleted->id);
      }
      return;
    }
    std::string id;
    if (command_id == kNew) {
      if (!for_tabs_) {
        NewWorkspace(browser_);
        return;
      }
      // A workspace for the tabs, without leaving this one. The very first
      // workspace would take this window whole, so make it by hand.
      Profile* profile = browser_->GetProfile();
      std::vector<Workspace> workspaces = GetWorkspaces(profile);
      Workspace workspace;
      workspace.id = NewId(workspaces);
      workspace.name =
          "Workspace " + base::NumberToString(workspaces.size() + 1);
      workspace.color = ClampColor(static_cast<int>(
          workspaces.size() % kContainerColors.size()));
      workspaces.push_back(workspace);
      SaveList(profile, workspaces);
      id = workspace.id;
    } else if (command_id >= 0 &&
               static_cast<size_t>(command_id) < workspaces_.size()) {
      id = workspaces_[command_id].id;
    } else {
      return;
    }
    if (!for_tabs_) {
      SwitchToWorkspace(browser_, id);
      return;
    }
    std::vector<int> indices;
    TabStripModel* model = browser_->GetTabStripModel();
    for (const tabs::TabHandle& handle : tabs_) {
      const tabs::TabInterface* tab = handle.Get();
      const int index = tab ? model->GetIndexOfTab(tab)
                            : static_cast<int>(TabStripModel::kNoTab);
      if (index != TabStripModel::kNoTab) {
        indices.push_back(index);
      }
    }
    std::ranges::sort(indices);
    MoveTabsToWorkspace(browser_, indices, id);
  }

 private:
  void Build() {
    Profile* profile = browser_->GetProfile();
    workspaces_ = GetWorkspaces(profile);
    here_ = WorkspaceOf(browser_);
    for (size_t i = 0; i < workspaces_.size(); ++i) {
      AddItemWithIcon(static_cast<int>(i), Label(workspaces_[i]),
                      ColorDot(ContainerSkColor(workspaces_[i].color)));
    }
    if (!workspaces_.empty()) {
      AddSeparator(ui::NORMAL_SEPARATOR);
    }
    AddItem(kNew, u"New workspace");
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  std::vector<tabs::TabHandle> tabs_;
  const bool for_tabs_ = false;
  std::vector<Workspace> workspaces_;
  std::string here_;
};

class WorkspaceKeys;
std::map<BrowserWindowInterface*, std::unique_ptr<WorkspaceKeys>>& AllKeys();

// The keyboard shortcuts for one window, registered the way Mast's Alt +
// letter shortcuts are (mast_shortcuts.h), so a page that uses the same keys
// still gets them first. Which modifier pair they use is a pref
// (kWorkspaceKeysPref): with it, 1 to 9 go to a workspace, "." to the next
// and "," to the previous.
class WorkspaceKeys : public ui::AcceleratorTarget,
                      public views::WidgetObserver {
 public:
  WorkspaceKeys(BrowserWindowInterface* browser, views::Widget* widget)
      : browser_(browser), widget_(widget) {
    observation_.Observe(widget);
    prefs_.Init(browser_->GetProfile()->GetPrefs());
    prefs_.Add(kWorkspaceKeysPref,
               base::BindRepeating(&WorkspaceKeys::Register,
                                   base::Unretained(this)));
    did_close_ = browser_->RegisterBrowserDidClose(base::BindRepeating(
        [](BrowserWindowInterface* closed) { AllKeys().erase(closed); }));
    Register();
  }
  WorkspaceKeys(const WorkspaceKeys&) = delete;
  WorkspaceKeys& operator=(const WorkspaceKeys&) = delete;
  ~WorkspaceKeys() override { Unregister(); }

  // ui::AcceleratorTarget:
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    const auto it = actions_.find(accelerator);
    if (it == actions_.end()) {
      return false;
    }
    // Nothing to switch between: leave the keys to whoever else wants them.
    if (GetWorkspaces(browser_->GetProfile()).empty()) {
      return false;
    }
    if (it->second == kNext) {
      SwitchWorkspaceBy(browser_, 1);
    } else if (it->second == kPrevious) {
      SwitchWorkspaceBy(browser_, -1);
    } else {
      SwitchToWorkspaceAt(browser_, static_cast<size_t>(it->second));
    }
    return true;
  }
  bool CanHandleAccelerators() const override { return true; }

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override {
    Unregister();
    observation_.Reset();
    widget_ = nullptr;
  }

 private:
  enum { kNext = -1, kPrevious = -2 };

  void Register() {
    Unregister();
    views::FocusManager* focus = widget_ ? widget_->GetFocusManager() : nullptr;
    if (!focus) {
      return;
    }
    const std::string keys =
        browser_->GetProfile()->GetPrefs()->GetString(kWorkspaceKeysPref);
    int modifiers = 0;
    if (keys == "ctrl+shift") {
      modifiers = ui::EF_CONTROL_DOWN | ui::EF_SHIFT_DOWN;
    } else if (keys == "ctrl+alt") {
      modifiers = ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN;
    } else if (keys == "alt+shift") {
      modifiers = ui::EF_ALT_DOWN | ui::EF_SHIFT_DOWN;
    } else {
      return;  // "off"
    }
    for (int i = 0; i < 9; ++i) {
      Add(focus, static_cast<ui::KeyboardCode>(ui::VKEY_1 + i), modifiers, i);
    }
    Add(focus, ui::VKEY_OEM_PERIOD, modifiers, kNext);
    Add(focus, ui::VKEY_OEM_COMMA, modifiers, kPrevious);
  }

  void Add(views::FocusManager* focus,
           ui::KeyboardCode key,
           int modifiers,
           int action) {
    const ui::Accelerator accelerator(key, modifiers);
    actions_.emplace(accelerator, action);
    focus->RegisterAccelerator(accelerator,
                               ui::AcceleratorManager::kNormalPriority, this);
  }

  void Unregister() {
    if (widget_) {
      if (views::FocusManager* focus = widget_->GetFocusManager()) {
        focus->UnregisterAccelerators(this);
      }
    }
    actions_.clear();
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  raw_ptr<views::Widget> widget_;
  std::map<ui::Accelerator, int> actions_;
  PrefChangeRegistrar prefs_;
  base::CallbackListSubscription did_close_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{
      this};
};

std::map<BrowserWindowInterface*, std::unique_ptr<WorkspaceKeys>>& AllKeys() {
  static base::NoDestructor<
      std::map<BrowserWindowInterface*, std::unique_ptr<WorkspaceKeys>>>
      all;
  return *all;
}

}  // namespace

std::vector<Workspace> GetWorkspaces(Profile* profile) {
  std::vector<Workspace> workspaces;
  if (!Usable(profile)) {
    return workspaces;
  }
  for (const base::Value& value :
       profile->GetPrefs()->GetList(kWorkspacesPref)) {
    if (std::optional<Workspace> workspace = FromValue(value)) {
      workspaces.push_back(std::move(*workspace));
    }
  }
  return workspaces;
}

std::optional<Workspace> FindWorkspace(Profile* profile, std::string_view id) {
  for (Workspace& workspace : GetWorkspaces(profile)) {
    if (workspace.id == id) {
      return std::move(workspace);
    }
  }
  return std::nullopt;
}

std::string ActiveWorkspace(Profile* profile) {
  if (!Usable(profile)) {
    return std::string();
  }
  const std::string id = profile->GetPrefs()->GetString(kActiveWorkspacePref);
  return FindWorkspace(profile, id) ? id : std::string();
}

std::string WorkspaceOf(BrowserWindowInterface* browser) {
  WorkspaceState* state =
      browser ? WorkspaceState::Get(browser->GetProfile()) : nullptr;
  return state ? state->IdOf(browser) : std::string();
}

BrowserWindowInterface* WorkspaceWindow(Profile* profile, std::string_view id) {
  WorkspaceState* state = WorkspaceState::Get(profile);
  return state ? state->WindowOf(id) : nullptr;
}

int WorkspaceTabCount(Profile* profile, std::string_view id) {
  BrowserWindowInterface* window = WorkspaceWindow(profile, id);
  return window ? window->GetTabStripModel()->count() : 0;
}

Workspace NewWorkspace(BrowserWindowInterface* from, std::string_view name) {
  Workspace workspace;
  WorkspaceState* state =
      from ? WorkspaceState::Get(from->GetProfile()) : nullptr;
  if (!state) {
    return workspace;
  }
  Profile* profile = state->profile();
  std::vector<Workspace> workspaces = GetWorkspaces(profile);
  if (workspaces.size() >= kMaxWorkspaces) {
    return workspace;
  }
  workspace.id = NewId(workspaces);
  workspace.name =
      name.empty() ? "Workspace " + base::NumberToString(workspaces.size() + 1)
                   : std::string(name);
  workspace.color =
      ClampColor(static_cast<int>(workspaces.size() % kContainerColors.size()));
  const bool first = workspaces.empty();
  workspaces.push_back(workspace);
  SaveList(profile, workspaces);

  if (first && IsNormal(from) && state->IdOf(from).empty()) {
    // The tabs you have become the first workspace.
    state->SetWindow(from, workspace.id);
    state->SetActive(workspace.id);
    return workspace;
  }
  BrowserWindowInterface* place = PlaceFor(state, from);
  if (BrowserWindowInterface* window =
          MakeWindow(state, workspace.id, place, /*with_new_tab=*/true)) {
    state->BringToFront(window, place);
  }
  return workspace;
}

bool EditWorkspace(Profile* profile,
                   std::string_view id,
                   std::string_view name,
                   std::string_view icon,
                   int color) {
  std::vector<Workspace> workspaces = GetWorkspaces(profile);
  for (Workspace& workspace : workspaces) {
    if (workspace.id == id) {
      workspace.name = std::string(name);
      workspace.icon = std::string(icon);
      workspace.color = ClampColor(color);
      SaveList(profile, workspaces);
      return true;
    }
  }
  return false;
}

bool MoveWorkspace(Profile* profile, std::string_view id, size_t to) {
  std::vector<Workspace> workspaces = GetWorkspaces(profile);
  const auto from = std::ranges::find_if(
      workspaces, [&](const Workspace& w) { return w.id == id; });
  if (from == workspaces.end()) {
    return false;
  }
  Workspace moved = std::move(*from);
  workspaces.erase(from);
  to = std::min(to, workspaces.size());
  workspaces.insert(workspaces.begin() + to, std::move(moved));
  SaveList(profile, workspaces);
  return true;
}

void SwitchToWorkspace(BrowserWindowInterface* from, const std::string& id) {
  WorkspaceState* state =
      from ? WorkspaceState::Get(from->GetProfile()) : nullptr;
  if (!state || !FindWorkspace(state->profile(), id)) {
    return;
  }
  BrowserWindowInterface* place = PlaceFor(state, from);
  BrowserWindowInterface* target = state->WindowOf(id);
  if (!target) {
    target = MakeWindow(state, id, place, /*with_new_tab=*/true);
  }
  if (target) {
    state->BringToFront(target, place);
  }
}

void SwitchWorkspaceBy(BrowserWindowInterface* from, int step) {
  if (!from) {
    return;
  }
  Profile* profile = from->GetProfile();
  const std::vector<Workspace> workspaces = GetWorkspaces(profile);
  if (workspaces.empty()) {
    return;
  }
  std::string here = WorkspaceOf(from);
  if (here.empty()) {
    here = ActiveWorkspace(profile);
  }
  const auto it = std::ranges::find_if(
      workspaces, [&](const Workspace& w) { return w.id == here; });
  const int count = static_cast<int>(workspaces.size());
  int index = it == workspaces.end()
                  ? (step > 0 ? 0 : count - 1)
                  : static_cast<int>(it - workspaces.begin()) + step;
  index = ((index % count) + count) % count;
  SwitchToWorkspace(from, workspaces[index].id);
}

void SwitchToWorkspaceAt(BrowserWindowInterface* from, size_t index) {
  if (!from) {
    return;
  }
  const std::vector<Workspace> workspaces = GetWorkspaces(from->GetProfile());
  if (index < workspaces.size()) {
    SwitchToWorkspace(from, workspaces[index].id);
  }
}

void MoveTabsToWorkspace(BrowserWindowInterface* source,
                         const std::vector<int>& tab_indices,
                         const std::string& id) {
  WorkspaceState* state =
      source ? WorkspaceState::Get(source->GetProfile()) : nullptr;
  if (!state || tab_indices.empty() ||
      !FindWorkspace(state->profile(), id) || state->IdOf(source) == id) {
    return;
  }
  BrowserWindowInterface* target = state->WindowOf(id);
  if (!target) {
    target = MakeWindow(state, id, PlaceFor(state, source),
                        /*with_new_tab=*/false);
  }
  if (!target) {
    return;
  }
  // The last tab leaving closes `source`. If that leaves nothing on screen,
  // a workspace comes to the front (WorkspaceState::AfterClose).
  MoveTabsQuietly(source, target, tab_indices);
}

void DeleteWorkspace(Profile* profile, const std::string& id) {
  WorkspaceState* state = WorkspaceState::Get(profile);
  if (!state) {
    return;
  }
  // One undo at a time: the one before this is final now.
  state->FinishDelete();
  std::vector<Workspace> workspaces = GetWorkspaces(profile);
  const auto it = std::ranges::find_if(
      workspaces, [&](const Workspace& w) { return w.id == id; });
  if (it == workspaces.end()) {
    return;
  }
  const Workspace removed = *it;
  const size_t index = static_cast<size_t>(it - workspaces.begin());
  workspaces.erase(it);
  BrowserWindowInterface* window = state->WindowOf(id);
  const bool was_active = ActiveWorkspace(profile) == id;
  SaveList(profile, workspaces);
  if (workspaces.empty()) {
    // The last workspace: its tabs stay, in an ordinary window.
    state->SetActive(std::string());
    if (window) {
      state->SetWindow(window, std::string());
      if (!IsOnScreen(window)) {
        window->GetWindow()->Show();
      }
    }
    return;
  }
  if (window && IsOnScreen(window)) {
    if (was_active) {
      // Its neighbour takes its place on screen.
      SwitchToWorkspace(window,
                        workspaces[std::min(index, workspaces.size() - 1)].id);
    }
    base::AutoReset<bool> guard(&state->switching, true);
    window->GetWindow()->Hide();
  }
  // Its window waits, parked, for the undo time; then it closes.
  state->deleted = removed;
  state->deleted_index = index;
  state->deleted_timer.Start(FROM_HERE, kUndoTime,
                             base::BindOnce(&WorkspaceState::FinishDelete,
                                            base::Unretained(state)));
}

std::optional<Workspace> DeletedWorkspace(Profile* profile) {
  WorkspaceState* state = WorkspaceState::Get(profile);
  return state ? state->deleted : std::nullopt;
}

bool UndoDeleteWorkspace(Profile* profile) {
  WorkspaceState* state = WorkspaceState::Get(profile);
  if (!state || !state->deleted) {
    return false;
  }
  const Workspace workspace = *state->deleted;
  state->deleted.reset();
  state->deleted_timer.Stop();
  std::vector<Workspace> workspaces = GetWorkspaces(profile);
  if (std::ranges::any_of(
          workspaces, [&](const Workspace& w) { return w.id == workspace.id; })) {
    return false;
  }
  // Back in its place on the list. Its window never closed: it is still
  // parked, with its tabs as they were.
  workspaces.insert(
      workspaces.begin() + std::min(state->deleted_index, workspaces.size()),
      workspace);
  SaveList(profile, workspaces);
  return true;
}

base::CallbackListSubscription AddWorkspacesChangedCallback(
    base::RepeatingClosure callback) {
  return Changed().Add(std::move(callback));
}

void AttachWorkspaces(BrowserWindowInterface* browser) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !WorkspaceState::Get(browser->GetProfile()) ||
      AllKeys().contains(browser)) {
    return;
  }
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!browser_view || !browser_view->GetWidget()) {
    return;
  }
  AllKeys().emplace(browser, std::make_unique<WorkspaceKeys>(
                                 browser, browser_view->GetWidget()));
}

std::unique_ptr<ui::SimpleMenuModel> WorkspaceSwitcherMenu(
    BrowserWindowInterface* browser) {
  if (!browser || !WorkspaceState::Get(browser->GetProfile())) {
    return nullptr;
  }
  return std::make_unique<WorkspaceMenu>(browser);
}

std::unique_ptr<ui::SimpleMenuModel> WorkspaceMenuForTab(
    BrowserWindowInterface* browser,
    TabStripModel* tab_strip,
    tabs::TabHandle tab) {
  if (!browser || !tab_strip || !WorkspaceState::Get(browser->GetProfile())) {
    return nullptr;
  }
  return std::make_unique<WorkspaceMenu>(browser,
                                         tab_strip->GetTabsForCommand(tab));
}

// --- mast_workspace_hooks.h --------------------------------------------------

void WorkspaceWindowRestored(
    BrowserWindowInterface* browser,
    const std::map<std::string, std::string>& extra_data) {
  // The window's tiles are in the same data (mast_tiles.h).
  TilesWindowRestored(browser, extra_data);
  const auto it = extra_data.find(kWorkspaceExtraDataKey);
  if (!browser || it == extra_data.end() || it->second.empty()) {
    return;
  }
  WorkspaceState* state = WorkspaceState::Get(browser->GetProfile());
  // A workspace has one window. A second window that claims it (an old copy
  // from "recently closed") comes back as an ordinary one.
  if (!state || !FindWorkspace(state->profile(), it->second) ||
      state->WindowOf(it->second)) {
    return;
  }
  state->SetWindow(browser, it->second);
}

bool ShowsRestoredWindow(BrowserWindowInterface* browser) {
  const std::string id = WorkspaceOf(browser);
  return id.empty() || id == ActiveWorkspace(browser->GetProfile());
}

BrowserWindowInterface* WorkspacesRestored(Profile* profile,
                                           BrowserWindowInterface* browser) {
  WorkspaceState* state = WorkspaceState::Get(profile);
  if (!state) {
    return browser;
  }
  // By what each window is, not by whether it is visible yet: showing a
  // window can be put off until its own UI is ready.
  bool any_shown = false;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* window) {
        any_shown = any_shown || (IsNormal(window) && ShowsRestoredWindow(window));
        return !any_shown;
      });
  if (!any_shown) {
    // The workspace that was in front has no window (it closed, or it never
    // had one), and there is no ordinary window: show another workspace.
    for (const Workspace& workspace : GetWorkspaces(profile)) {
      if (BrowserWindowInterface* window = state->WindowOf(workspace.id)) {
        state->BringToFront(window, nullptr);
        return window;
      }
    }
    return browser;
  }
  if (browser && !ShowsRestoredWindow(browser)) {
    // Never a parked window: the workspace in front, if it has a window.
    return state->WindowOf(ActiveWorkspace(profile));
  }
  return browser;
}

void AddWorkspaceExtraData(BrowserWindowInterface* browser,
                           std::map<std::string, std::string>* extra_data) {
  const std::string id = WorkspaceOf(browser);
  if (!id.empty()) {
    (*extra_data)[kWorkspaceExtraDataKey] = id;
  }
}

std::unique_ptr<sessions::SessionCommand> WorkspaceSessionCommand(
    BrowserWindowInterface* browser) {
  const std::string id = WorkspaceOf(browser);
  if (id.empty()) {
    return nullptr;
  }
  return sessions::CreateAddWindowExtraDataCommand(browser->GetSessionID(),
                                                   kWorkspaceExtraDataKey, id);
}

std::vector<std::unique_ptr<sessions::SessionCommand>> WindowSessionCommands(
    BrowserWindowInterface* browser) {
  std::vector<std::unique_ptr<sessions::SessionCommand>> commands;
  if (auto workspace = WorkspaceSessionCommand(browser)) {
    commands.push_back(std::move(workspace));
  }
  if (auto tiles = TilesSessionCommand(browser)) {
    commands.push_back(std::move(tiles));
  }
  return commands;
}

bool WorkspaceCloseRequested(BrowserWindowInterface* browser) {
  if (!IsNormal(browser) || browser->GetTabStripModel()->empty()) {
    return false;
  }
  WorkspaceState* state = WorkspaceState::Get(browser->GetProfile());
  if (!state || state->exiting() || state->MayClose(browser)) {
    return false;
  }
  if (state->OnScreenCount(browser) == 0) {
    if (!state->HasParkedWindows(browser)) {
      // The only window there is: an ordinary close, which quits and saves it.
      return false;
    }
    // The last window on screen, with workspaces parked behind it: quit, so
    // all of them are saved, instead of leaving Mast running unseen.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&chrome::AttemptUserExit));
    return true;
  }
  if (!state->IdOf(browser).empty()) {
    // A workspace's window among other windows: park it with its tabs.
    browser->GetWindow()->Hide();
    return true;
  }
  return false;
}

}  // namespace mast
