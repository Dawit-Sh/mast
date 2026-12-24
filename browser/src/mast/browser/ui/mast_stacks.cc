// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_stacks.h"

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_tiles.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/accelerator_manager.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace mast {

namespace {

class Stacks;

std::map<BrowserWindowInterface*, std::unique_ptr<Stacks>>& All() {
  static base::NoDestructor<
      std::map<BrowserWindowInterface*, std::unique_ptr<Stacks>>>
      all;
  return *all;
}

class Stacks : public TabStripModelObserver,
               public ui::AcceleratorTarget,
               public views::WidgetObserver {
 public:
  Stacks(BrowserWindowInterface* browser, views::Widget* widget)
      : browser_(browser), widget_(widget) {
    widget_observation_.Observe(widget);
    browser_->GetTabStripModel()->AddObserver(this);
    prefs_.Init(browser_->GetProfile()->GetPrefs());
    prefs_.Add(kStacksAccordionPref,
               base::BindRepeating(&Stacks::FoldLater, base::Unretained(this)));
    prefs_.Add(kSplitKeysPref,
               base::BindRepeating(&Stacks::Register, base::Unretained(this)));
    did_close_ = browser_->RegisterBrowserDidClose(base::BindRepeating(
        [](BrowserWindowInterface* closed) { All().erase(closed); }));
    Register();
  }
  Stacks(const Stacks&) = delete;
  Stacks& operator=(const Stacks&) = delete;
  ~Stacks() override { Unregister(); }

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* tab_strip_model,
                              const TabStripModelChange& change,
                              const TabStripSelectionChange& selection) override {
    if (selection.active_tab_changed()) {
      FoldLater();
    }
  }

  // ui::AcceleratorTarget:
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    const auto it = keys_.find(accelerator);
    if (it == keys_.end()) {
      return false;
    }
    TabStripModel* model = browser_->GetTabStripModel();
    const int active = model->active_index();
    if (active == TabStripModel::kNoTab) {
      return false;
    }
    const std::optional<split_tabs::SplitTabId> split =
        model->GetSplitForTab(active);
    switch (it->second) {
      case kSideBySide:
      case kStacked: {
        // Three or four tabs selected, or a tab that is tiled: the keys
        // arrange tiles (mast_tiles.h). Otherwise they split the tab in two.
        if (TileWithKeys(browser_, it->second == kSideBySide
                                       ? TileLayout::kColumns
                                       : TileLayout::kRows)) {
          return true;
        }
        const split_tabs::SplitTabLayout layout =
            it->second == kSideBySide ? split_tabs::SplitTabLayout::kSideBySide
                                      : split_tabs::SplitTabLayout::kStacked;
        if (split) {
          model->UpdateSplitLayout(*split, layout);
        } else {
          chrome::NewSplitTab(browser_, layout,
                              split_tabs::SplitTabCreatedSource::kKeyboardShortcut);
        }
        return true;
      }
      case kGrid:
        return TileWithKeys(browser_, TileLayout::kGrid);
      case kSwap:
        if (!split) {
          return false;
        }
        model->ReverseTabsInSplit(*split);
        return true;
      case kUnsplit:
        if (UntileActiveTab(browser_)) {
          return true;
        }
        if (!split) {
          return false;
        }
        model->RemoveSplit(*split);
        return true;
    }
    return false;
  }
  bool CanHandleAccelerators() const override { return true; }

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override {
    Unregister();
    browser_->GetTabStripModel()->RemoveObserver(this);
    widget_observation_.Reset();
    widget_ = nullptr;
  }

 private:
  enum Action { kSideBySide, kStacked, kGrid, kSwap, kUnsplit };

  // Not from inside the tab strip's own notification: it doesn't allow
  // changes while it is telling observers about one.
  void FoldLater() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&Stacks::Fold, weak_factory_.GetWeakPtr()));
  }

  // Accordion: every stack but the one the active tab is in folds.
  void Fold() {
    if (!widget_ ||
        !browser_->GetProfile()->GetPrefs()->GetBoolean(kStacksAccordionPref)) {
      return;
    }
    TabStripModel* model = browser_->GetTabStripModel();
    if (!model->SupportsTabGroups() ||
        model->active_index() == TabStripModel::kNoTab) {
      return;
    }
    const std::optional<tab_groups::TabGroupId> here =
        model->GetTabGroupForTab(model->active_index());
    for (const tab_groups::TabGroupId& id :
         model->group_model()->ListTabGroups()) {
      if ((here && *here == id) || model->IsGroupCollapsed(id)) {
        continue;
      }
      const TabGroup* group = model->group_model()->GetTabGroup(id);
      if (!group || !group->visual_data()) {
        continue;
      }
      model->ChangeTabGroupVisuals(
          id, tab_groups::TabGroupVisualData(group->visual_data()->title(),
                                             group->visual_data()->color(),
                                             /*is_collapsed=*/true));
    }
  }

  void Register() {
    Unregister();
    views::FocusManager* focus = widget_ ? widget_->GetFocusManager() : nullptr;
    if (!focus ||
        !browser_->GetProfile()->GetPrefs()->GetBoolean(kSplitKeysPref)) {
      return;
    }
    Add(focus, ui::VKEY_F9, ui::EF_CONTROL_DOWN, kSideBySide);
    Add(focus, ui::VKEY_F8, ui::EF_CONTROL_DOWN, kStacked);
    Add(focus, ui::VKEY_F7, ui::EF_CONTROL_DOWN, kGrid);
    Add(focus, ui::VKEY_F9, ui::EF_CONTROL_DOWN | ui::EF_SHIFT_DOWN, kSwap);
    Add(focus, ui::VKEY_F8, ui::EF_CONTROL_DOWN | ui::EF_SHIFT_DOWN, kUnsplit);
  }

  void Add(views::FocusManager* focus,
           ui::KeyboardCode key,
           int modifiers,
           Action action) {
    const ui::Accelerator accelerator(key, modifiers);
    keys_.emplace(accelerator, action);
    focus->RegisterAccelerator(accelerator,
                               ui::AcceleratorManager::kNormalPriority, this);
  }

  void Unregister() {
    if (widget_) {
      if (views::FocusManager* focus = widget_->GetFocusManager()) {
        focus->UnregisterAccelerators(this);
      }
    }
    keys_.clear();
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  raw_ptr<views::Widget> widget_;
  std::map<ui::Accelerator, Action> keys_;
  PrefChangeRegistrar prefs_;
  base::CallbackListSubscription did_close_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
  base::WeakPtrFactory<Stacks> weak_factory_{this};
};

}  // namespace

void AttachStacks(BrowserWindowInterface* browser) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !browser->GetProfile() || All().contains(browser)) {
    return;
  }
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!browser_view || !browser_view->GetWidget()) {
    return;
  }
  All().emplace(browser, std::make_unique<Stacks>(browser,
                                                  browser_view->GetWidget()));
}

}  // namespace mast
