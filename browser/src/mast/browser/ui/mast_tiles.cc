// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_tiles.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "components/sessions/core/session_service_commands.h"
#include "components/split_tabs/split_tab_id.h"
#include "content/public/browser/web_contents.h"
#include "mast/browser/ui/mast_tile_hooks.h"
#include "ui/base/cursor/cursor.h"
#include "ui/base/cursor/mojom/cursor_type.mojom-shared.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/events/event.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace mast {

namespace {

// The space between two tiles, which is also what you drag to resize them;
// the space around them all; and the least a tile can be dragged down to.
constexpr int kGap = 6;
constexpr int kEdge = 4;
constexpr int kMinTile = 160;
// The line around the tile in use.
constexpr int kOutline = 1;
constexpr size_t kMaxTiles = 4;

struct TileSet {
  // Two to four tabs, in tab strip order, which is the order they are shown.
  std::vector<tabs::TabHandle> tabs;
  TileLayout layout = TileLayout::kColumns;
  // Where the gaps sit, as fractions of the width or height the tiles share.
  // Columns and rows: one per gap, rising. A grid: [0] between its columns,
  // [1] between its rows.
  std::vector<double> at;
};

// Every tile the same size.
void Even(TileSet* set) {
  set->at.clear();
  const size_t count = set->tabs.size();
  // Two tiles as a grid are two columns.
  if (set->layout == TileLayout::kGrid && count > 2) {
    set->at = {0.5, 0.5};
    return;
  }
  for (size_t i = 1; i < count; ++i) {
    set->at.push_back(static_cast<double>(i) / count);
  }
}

// `count` pieces of `length` starting at `origin`, kGap apart, cut at `at`.
// Each is {start, size}.
std::vector<std::pair<int, int>> Pieces(int origin,
                                        int length,
                                        const std::vector<double>& at,
                                        size_t first,
                                        size_t count) {
  std::vector<std::pair<int, int>> pieces;
  const int usable =
      std::max(0, length - kGap * (static_cast<int>(count) - 1));
  int from = 0;
  for (size_t i = 0; i < count; ++i) {
    int to = usable;
    if (i + 1 < count && first + i < at.size()) {
      to = static_cast<int>(usable * at[first + i] + 0.5);
    }
    to = std::clamp(to, from, usable);
    pieces.emplace_back(origin + from + kGap * static_cast<int>(i), to - from);
    from = to;
  }
  return pieces;
}

// The tiles' rectangles inside `area`, in the set's order.
std::vector<gfx::Rect> Cells(const TileSet& set, gfx::Rect area) {
  area.Inset(kEdge);
  const size_t count = set.tabs.size();
  std::vector<gfx::Rect> cells;
  const bool grid = set.layout == TileLayout::kGrid && count > 2;
  if (!grid) {
    // Two tiles as a grid are two columns.
    const bool columns = set.layout != TileLayout::kRows;
    for (const auto& [start, size] :
         Pieces(columns ? area.x() : area.y(),
                columns ? area.width() : area.height(), set.at, 0, count)) {
      cells.push_back(columns
                          ? gfx::Rect(start, area.y(), size, area.height())
                          : gfx::Rect(area.x(), start, area.width(), size));
    }
    return cells;
  }
  // Two on top; below them one tile as wide as the window, or two more.
  const auto rows = Pieces(area.y(), area.height(), set.at, 1, 2);
  const auto columns = Pieces(area.x(), area.width(), set.at, 0, 2);
  cells.emplace_back(columns[0].first, rows[0].first, columns[0].second,
                     rows[0].second);
  cells.emplace_back(columns[1].first, rows[0].first, columns[1].second,
                     rows[0].second);
  if (count == 3) {
    cells.emplace_back(area.x(), rows[1].first, area.width(), rows[1].second);
  } else {
    cells.emplace_back(columns[0].first, rows[1].first, columns[0].second,
                       rows[1].second);
    cells.emplace_back(columns[1].first, rows[1].first, columns[1].second,
                       rows[1].second);
  }
  return cells;
}

// A gap you can drag: where it is, which way it moves, and which entry of
// TileSet::at it changes.
struct Gap {
  gfx::Rect rect;
  bool sideways = true;
  size_t at = 0;
};

std::vector<Gap> Gaps(const TileSet& set, const std::vector<gfx::Rect>& cells) {
  std::vector<Gap> gaps;
  const size_t count = cells.size();
  if (count < 2) {
    return gaps;
  }
  const bool grid = set.layout == TileLayout::kGrid && count > 2;
  if (!grid) {
    const bool columns = set.layout != TileLayout::kRows;
    for (size_t i = 0; i + 1 < count; ++i) {
      const gfx::Rect& cell = cells[i];
      gaps.push_back(
          {columns ? gfx::Rect(cell.right(), cell.y(), kGap, cell.height())
                   : gfx::Rect(cell.x(), cell.bottom(), cell.width(), kGap),
           columns, i});
    }
    return gaps;
  }
  const gfx::Rect& first = cells[0];
  gaps.push_back(
      {gfx::Rect(first.right(), first.y(), kGap, first.height()), true, 0});
  gaps.push_back({gfx::Rect(first.x(), first.bottom(),
                            cells[1].right() - first.x(), kGap),
                  false, 1});
  if (count == 4) {
    const gfx::Rect& third = cells[2];
    gaps.push_back(
        {gfx::Rect(third.right(), third.y(), kGap, third.height()), true, 0});
  }
  return gaps;
}

// A tile that isn't the active tab: a web view of Mast's own on that tab's
// page.
class TilePane : public views::WebView {
  METADATA_HEADER(TilePane, views::WebView)

 public:
  TilePane(content::BrowserContext* context,
           base::RepeatingCallback<void(TilePane*)> focused)
      : views::WebView(context), focused_(std::move(focused)) {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetVisible(false);
  }

 protected:
  // views::WebView: the page was clicked or took the focus some other way.
  // views::WebView would take the window's focus for itself here; instead
  // the tab becomes the active one, which moves its page into Chromium's own
  // view, and that one takes the focus.
  void OnWebContentsFocused(
      content::RenderWidgetHost* render_widget_host) override {
    focused_.Run(this);
  }

 private:
  base::RepeatingCallback<void(TilePane*)> focused_;
};

BEGIN_METADATA(TilePane)
END_METADATA

// The gap between tiles, to drag.
class TileDivider : public views::View {
  METADATA_HEADER(TileDivider, views::View)

 public:
  using Dragged = base::RepeatingCallback<void(size_t, bool, int)>;

  explicit TileDivider(Dragged dragged) : dragged_(std::move(dragged)) {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetVisible(false);
  }

  void Set(const Gap& gap) {
    sideways_ = gap.sideways;
    at_ = gap.at;
    SetBoundsRect(gap.rect);
  }

  // views::View:
  ui::Cursor GetCursor(const ui::MouseEvent& event) override {
    return ui::Cursor(sideways_ ? ui::mojom::CursorType::kEastWestResize
                                : ui::mojom::CursorType::kNorthSouthResize);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (!event.IsOnlyLeftMouseButton()) {
      return false;
    }
    last_ = Along(event);
    return true;
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override {
    const int now = Along(event);
    if (now != last_) {
      const int pixels = now - last_;
      last_ = now;
      dragged_.Run(at_, sideways_, pixels);
    }
    return true;
  }

 private:
  // In the window, not in this view: the view moves as it is dragged.
  int Along(const ui::MouseEvent& event) const {
    const gfx::Point point = event.root_location();
    return sideways_ ? point.x() : point.y();
  }

  Dragged dragged_;
  bool sideways_ = true;
  size_t at_ = 0;
  int last_ = 0;
};

BEGIN_METADATA(TileDivider)
END_METADATA

class Tiles;

std::map<BrowserWindowInterface*, std::unique_ptr<Tiles>>& All() {
  static base::NoDestructor<
      std::map<BrowserWindowInterface*, std::unique_ptr<Tiles>>>
      all;
  return *all;
}

// Tiles read from the session file for a window whose tabs are not back yet.
std::map<BrowserWindowInterface*, std::string>& Pending() {
  static base::NoDestructor<std::map<BrowserWindowInterface*, std::string>>
      pending;
  return *pending;
}

const char* LayoutLetter(TileLayout layout) {
  switch (layout) {
    case TileLayout::kColumns:
      return "c";
    case TileLayout::kRows:
      return "r";
    case TileLayout::kGrid:
      return "g";
  }
  return "c";
}

std::vector<std::string> Split(const std::string& text, const char* by) {
  return base::SplitString(text, by, base::TRIM_WHITESPACE,
                           base::SPLIT_WANT_NONEMPTY);
}

std::vector<tabs::TabInterface*> SelectedTabs(TabStripModel* model) {
  std::vector<tabs::TabInterface*> selected;
  for (int i = 0; i < model->count(); ++i) {
    if (model->IsTabSelected(i)) {
      selected.push_back(model->GetTabAtIndex(i));
    }
  }
  return selected;
}

// A window's tiles.
class Tiles : public TabStripModelObserver, public views::WidgetObserver {
 public:
  Tiles(BrowserWindowInterface* browser,
        views::Widget* widget,
        MultiContentsView* host)
      : browser_(browser), widget_(widget), host_(host) {
    widget_observation_.Observe(widget);
    browser_->GetTabStripModel()->AddObserver(this);
    did_close_ = browser_->RegisterBrowserDidClose(base::BindRepeating(
        [](BrowserWindowInterface* closed) { All().erase(closed); }));
  }
  Tiles(const Tiles&) = delete;
  Tiles& operator=(const Tiles&) = delete;
  ~Tiles() override = default;

  const views::View* host() const { return host_; }
  Profile* profile() const { return browser_->GetProfile(); }
  base::WeakPtr<Tiles> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }

  // The window's tiles as text, for the session file: sets apart by ';',
  // each "<c|r|g>:<its tabs' places in the tab strip>:<its gaps, in
  // thousandths>".
  std::string Spec() const {
    TabStripModel* model = browser_->GetTabStripModel();
    std::vector<std::string> specs;
    for (const TileSet& set : sets_) {
      std::vector<std::string> places;
      for (const tabs::TabHandle& handle : set.tabs) {
        const tabs::TabInterface* tab = handle.Get();
        const int index =
            tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
        if (index != TabStripModel::kNoTab) {
          places.push_back(base::NumberToString(index));
        }
      }
      if (places.size() != set.tabs.size()) {
        continue;
      }
      std::vector<std::string> gaps;
      for (double at : set.at) {
        gaps.push_back(base::NumberToString(static_cast<int>(at * 1000 + 0.5)));
      }
      specs.push_back(base::StrCat({LayoutLetter(set.layout), ":",
                                    base::JoinString(places, ","), ":",
                                    base::JoinString(gaps, ",")}));
    }
    return base::JoinString(specs, ";");
  }

  // Puts back the tiles Spec() wrote, once the window's tabs are back.
  // Whatever no longer fits (a tab that didn't come back) is left out.
  void Restore(const std::string& spec) {
    TabStripModel* model = browser_->GetTabStripModel();
    for (const std::string& one : Split(spec, ";")) {
      const std::vector<std::string> parts = Split(one, ":");
      if (parts.size() < 2) {
        continue;
      }
      TileSet set;
      set.layout = parts[0] == "r"   ? TileLayout::kRows
                   : parts[0] == "g" ? TileLayout::kGrid
                                     : TileLayout::kColumns;
      bool fits = true;
      for (const std::string& place : Split(parts[1], ",")) {
        int index = -1;
        tabs::TabInterface* tab =
            base::StringToInt(place, &index) && index >= 0 &&
                    index < model->count()
                ? model->GetTabAtIndex(index)
                : nullptr;
        if (!tab || SetOf(tab) >= 0 || model->GetSplitForTab(index) ||
            std::ranges::contains(set.tabs, tab->GetHandle())) {
          fits = false;
          break;
        }
        set.tabs.push_back(tab->GetHandle());
      }
      if (!fits || set.tabs.size() < 2 || set.tabs.size() > kMaxTiles) {
        continue;
      }
      Even(&set);
      // The gaps where they were, if they still make sense.
      std::vector<double> at;
      if (parts.size() > 2) {
        for (const std::string& gap : Split(parts[2], ",")) {
          int thousandths = 0;
          if (base::StringToInt(gap, &thousandths)) {
            at.push_back(thousandths / 1000.0);
          }
        }
      }
      const bool grid = set.layout == TileLayout::kGrid && set.tabs.size() > 2;
      bool sane = at.size() == set.at.size();
      for (size_t i = 0; sane && i < at.size(); ++i) {
        sane = at[i] > 0.05 && at[i] < 0.95 &&
               (grid || i == 0 || at[i] > at[i - 1] + 0.05);
      }
      if (sane) {
        set.at = at;
      }
      sets_.push_back(std::move(set));
    }
    saved_ = spec;
    Update();
  }

  // The set `tab` is in: its place in `sets_`, or -1.
  int SetOf(const tabs::TabInterface* tab) const {
    if (!tab) {
      return -1;
    }
    for (size_t i = 0; i < sets_.size(); ++i) {
      for (const tabs::TabHandle& handle : sets_[i].tabs) {
        if (handle.Get() == tab) {
          return static_cast<int>(i);
        }
      }
    }
    return -1;
  }

  // What a tab's menu would tile: the selected tabs if the tab is one of
  // several, otherwise the tab next to what is on screen now.
  std::vector<tabs::TabInterface*> Targets(tabs::TabInterface* tab) const {
    std::vector<tabs::TabInterface*> targets;
    TabStripModel* model = browser_->GetTabStripModel();
    const int index = model->GetIndexOfTab(tab);
    if (index == TabStripModel::kNoTab) {
      return targets;
    }
    std::vector<tabs::TabInterface*> selected = SelectedTabs(model);
    if (model->IsTabSelected(index) && selected.size() >= 2) {
      return selected;
    }
    tabs::TabInterface* active = model->GetActiveTab();
    const int set = SetOf(active);
    if (set >= 0) {
      for (const tabs::TabHandle& handle : sets_[set].tabs) {
        if (handle.Get()) {
          targets.push_back(handle.Get());
        }
      }
    } else if (active) {
      targets.push_back(active);
    }
    if (!std::ranges::contains(targets, tab)) {
      targets.push_back(tab);
    }
    return targets;
  }

  // Tiles `tabs` together. Not from inside a tab strip notification: it can
  // take tabs out of Chromium's split views and change the active tab.
  void Tile(const std::vector<tabs::TabInterface*>& tabs, TileLayout layout) {
    if (!host_ || tabs.size() < 2 || tabs.size() > kMaxTiles) {
      return;
    }
    TabStripModel* model = browser_->GetTabStripModel();
    std::vector<tabs::TabHandle> handles;
    for (tabs::TabInterface* tab : tabs) {
      if (!tab || model->GetIndexOfTab(tab) == TabStripModel::kNoTab) {
        return;
      }
      handles.push_back(tab->GetHandle());
    }
    // Out of Chromium's split views, and out of the tiles they were in.
    for (const tabs::TabHandle& handle : handles) {
      tabs::TabInterface* tab = handle.Get();
      const int index =
          tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
      if (index == TabStripModel::kNoTab) {
        return;
      }
      if (const std::optional<split_tabs::SplitTabId> split =
              model->GetSplitForTab(index)) {
        model->RemoveSplit(*split);
      }
    }
    for (TileSet& set : sets_) {
      const size_t before = set.tabs.size();
      std::erase_if(set.tabs, [&](const tabs::TabHandle& handle) {
        return std::ranges::contains(handles, handle);
      });
      if (set.tabs.size() != before) {
        Even(&set);
      }
    }
    TileSet set;
    set.tabs = handles;
    set.layout = layout;
    Even(&set);
    sets_.push_back(std::move(set));
    // One of them is in front, so the tiles are on screen.
    tabs::TabInterface* active = model->GetActiveTab();
    if (!active || !std::ranges::contains(handles, active->GetHandle())) {
      if (tabs::TabInterface* first = handles[0].Get()) {
        model->ActivateTabAt(model->GetIndexOfTab(first));
      }
    }
    Update();
  }

  // The active tab's tiles in another arrangement. False if it isn't tiled.
  bool Arrange(TileLayout layout) {
    const int set = SetOf(browser_->GetTabStripModel()->GetActiveTab());
    if (set < 0) {
      return false;
    }
    sets_[set].layout = layout;
    Even(&sets_[set]);
    Update();
    return true;
  }

  // The tabs tiled with `tab` are separate tabs again. False if it isn't
  // tiled.
  bool Untile(const tabs::TabInterface* tab) {
    const int set = SetOf(tab);
    if (set < 0) {
      return false;
    }
    sets_.erase(sets_.begin() + set);
    Update();
    return true;
  }

  void Clear() {
    sets_.clear();
    Update();
  }

  // A tile lets go of `contents`: Chromium is about to show it itself.
  void Release(content::WebContents* contents) {
    for (TilePane* pane : panes_) {
      if (pane->web_contents() == contents) {
        pane->SetWebContents(nullptr);
      }
    }
  }

  // MultiContentsView's layout: the active tab's cell of `rect`, or `rect`
  // if no tiles are on screen.
  gfx::Rect CellFor(const gfx::Size& size, const gfx::Rect& rect) {
    if (!host_ || shown_ < 0 || shown_ >= static_cast<int>(sets_.size())) {
      return rect;
    }
    const TileSet& set = sets_[shown_];
    const tabs::TabInterface* active =
        browser_->GetTabStripModel()->GetActiveTab();
    const auto it = std::ranges::find_if(
        set.tabs,
        [&](const tabs::TabHandle& handle) { return handle.Get() == active; });
    if (!active || it == set.tabs.end()) {
      return rect;
    }
    // What follows runs only for the window's real layout, not for a question
    // about some other size, and changes bounds only: nothing here may ask
    // for a new layout.
    const bool real = size == host_->size();
    // A video gone full screen has the window to itself.
    if (PageIsFullscreen()) {
      if (real && !area_.IsEmpty()) {
        area_ = gfx::Rect();
        SetBounds();
      }
      return rect;
    }
    if (real && rect != area_) {
      area_ = rect;
      SetBounds();
    }
    const std::vector<gfx::Rect> cells = Cells(set, rect);
    return cells[it - set.tabs.begin()];
  }

  // TabStripModelObserver:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override {
    // A tab that left this window (closed, dragged out, moved to another
    // workspace) is let go now, before another window shows its page.
    for (TilePane* pane : panes_) {
      content::WebContents* contents = pane->web_contents();
      if (contents && tab_strip_model->GetIndexOfWebContents(contents) ==
                          TabStripModel::kNoTab) {
        pane->SetWebContents(nullptr);
      }
    }
    Update();
  }
  void OnSplitTabChanged(const SplitTabChange& change) override { Update(); }

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override {
    browser_->GetTabStripModel()->RemoveObserver(this);
    widget_observation_.Reset();
    // The views go with the window.
    pane_of_.clear();
    save_timer_.Stop();
    panes_.clear();
    dividers_.clear();
    backdrop_ = nullptr;
    outline_ = nullptr;
    host_ = nullptr;
    widget_ = nullptr;
    sets_.clear();
    shown_ = -1;
  }

 private:
  // The active tab's page is in full screen (a video, a game).
  bool PageIsFullscreen() const {
    const tabs::TabInterface* active =
        browser_->GetTabStripModel()->GetActiveTab();
    content::WebContents* contents = active ? active->GetContents() : nullptr;
    return contents && contents->IsFullscreen();
  }

  // Mast's own views inside MultiContentsView, made the first time tabs are
  // tiled in this window.
  void EnsureViews() {
    if (backdrop_ || !host_) {
      return;
    }
    // Under everything: what shows in the gaps.
    backdrop_ = host_->AddChildViewAt(std::make_unique<views::View>(), 0);
    backdrop_->SetProperty(views::kViewIgnoredByLayoutKey, true);
    backdrop_->SetCanProcessEventsWithinSubtree(false);
    backdrop_->SetBackground(views::CreateSolidBackground(kColorToolbar));
    backdrop_->SetVisible(false);
    // Around the tile in use: the outline a split view's pane in use has.
    outline_ = host_->AddChildView(std::make_unique<views::View>());
    outline_->SetProperty(views::kViewIgnoredByLayoutKey, true);
    outline_->SetCanProcessEventsWithinSubtree(false);
    outline_->SetBorder(views::CreateSolidBorder(
        kOutline, kColorMultiContentsViewActiveContentOutline));
    outline_->SetVisible(false);
    for (size_t i = 0; i + 1 < kMaxTiles; ++i) {
      panes_.push_back(host_->AddChildView(std::make_unique<TilePane>(
          browser_->GetProfile(),
          base::BindRepeating(&Tiles::OnPaneFocused,
                              weak_factory_.GetWeakPtr()))));
      dividers_.push_back(host_->AddChildView(std::make_unique<TileDivider>(
          base::BindRepeating(&Tiles::OnDividerDragged,
                              weak_factory_.GetWeakPtr()))));
    }
  }

  // Tabs that left the window or joined a split view of Chromium's leave
  // their tiles; a set down to one tab is no set; the rest follow the tab
  // strip's order.
  void Validate() {
    TabStripModel* model = browser_->GetTabStripModel();
    for (TileSet& set : sets_) {
      const size_t before = set.tabs.size();
      std::erase_if(set.tabs, [&](const tabs::TabHandle& handle) {
        const tabs::TabInterface* tab = handle.Get();
        const int index =
            tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
        return index == TabStripModel::kNoTab ||
               model->GetSplitForTab(index).has_value();
      });
      if (set.tabs.size() != before) {
        Even(&set);
      }
      std::ranges::sort(set.tabs, {}, [&](const tabs::TabHandle& handle) {
        return model->GetIndexOfTab(handle.Get());
      });
    }
    std::erase_if(sets_,
                  [](const TileSet& set) { return set.tabs.size() < 2; });
  }

  // Shows the active tab's tiles, or none.
  void Update() {
    if (!host_) {
      return;
    }
    Validate();
    Save();
    const int shown =
        host_->IsInSplitView()
            ? -1
            : SetOf(browser_->GetTabStripModel()->GetActiveTab());
    const bool changed = shown != shown_;
    shown_ = shown;
    if (shown_ < 0) {
      pane_of_.clear();
      if (backdrop_) {
        for (TilePane* pane : panes_) {
          pane->SetWebContents(nullptr);
          pane->SetVisible(false);
        }
        for (TileDivider* divider : dividers_) {
          divider->SetVisible(false);
        }
        backdrop_->SetVisible(false);
        outline_->SetVisible(false);
      }
      if (changed) {
        host_->InvalidateLayout();
      }
      return;
    }
    EnsureViews();
    if (area_.IsEmpty() && !PageIsFullscreen()) {
      area_ = host_->GetLocalBounds();
    }
    AssignPanes();
    // The active tab's page takes its cell (CellFor).
    host_->InvalidateLayout();
  }

  // Gives every tile but the active tab's a pane on its page, and shows what
  // belongs on screen.
  void AssignPanes() {
    if (!host_ || !backdrop_ || shown_ < 0) {
      return;
    }
    const TileSet& set = sets_[shown_];
    const tabs::TabInterface* active =
        browser_->GetTabStripModel()->GetActiveTab();

    // A pane that already shows a tile's page keeps it: moving a page between
    // views makes it flash.
    pane_of_.assign(set.tabs.size(), nullptr);
    std::vector<TilePane*> free;
    for (TilePane* pane : panes_) {
      bool kept = false;
      for (size_t i = 0; i < set.tabs.size() && !kept; ++i) {
        tabs::TabInterface* tab = set.tabs[i].Get();
        if (tab && tab != active && pane->web_contents() &&
            pane->web_contents() == tab->GetContents() && !pane_of_[i]) {
          pane_of_[i] = pane;
          kept = true;
        }
      }
      if (!kept) {
        pane->SetWebContents(nullptr);
        free.push_back(pane);
      }
    }
    for (size_t i = 0; i < set.tabs.size(); ++i) {
      tabs::TabInterface* tab = set.tabs[i].Get();
      if (!tab || tab == active || pane_of_[i] || free.empty()) {
        continue;
      }
      pane_of_[i] = free.back();
      free.pop_back();
      pane_of_[i]->SetWebContents(tab->GetContents());
    }
    SetBounds();
    for (TilePane* pane : pane_of_) {
      if (pane) {
        pane->SetVisible(true);
      }
    }
    for (TilePane* pane : free) {
      pane->SetVisible(false);
    }
    const size_t gaps = Gaps(set, Cells(set, area_)).size();
    for (size_t i = 0; i < dividers_.size(); ++i) {
      dividers_[i]->SetVisible(i < gaps);
    }
    backdrop_->SetVisible(true);
    outline_->SetVisible(true);
  }

  // Puts the panes, the gaps, the outline and the backdrop where `area_` has
  // them. Bounds only: this also runs in the middle of the window's layout.
  void SetBounds() {
    if (!host_ || !backdrop_ || shown_ < 0 ||
        shown_ >= static_cast<int>(sets_.size())) {
      return;
    }
    const TileSet& set = sets_[shown_];
    if (pane_of_.size() != set.tabs.size()) {
      return;
    }
    if (area_.IsEmpty()) {
      // Nothing of the tiles shows (a page is in full screen).
      for (TilePane* pane : panes_) {
        pane->SetBoundsRect(gfx::Rect());
      }
      for (TileDivider* divider : dividers_) {
        divider->SetBoundsRect(gfx::Rect());
      }
      outline_->SetBoundsRect(gfx::Rect());
      backdrop_->SetBoundsRect(gfx::Rect());
      return;
    }
    const std::vector<gfx::Rect> cells = Cells(set, area_);
    const tabs::TabInterface* active =
        browser_->GetTabStripModel()->GetActiveTab();
    for (size_t i = 0; i < set.tabs.size(); ++i) {
      if (pane_of_[i]) {
        pane_of_[i]->SetBoundsRect(cells[i]);
      } else if (set.tabs[i].Get() == active) {
        gfx::Rect around = cells[i];
        around.Outset(kOutline);
        outline_->SetBoundsRect(around);
      }
    }
    const std::vector<Gap> gaps = Gaps(set, cells);
    for (size_t i = 0; i < dividers_.size() && i < gaps.size(); ++i) {
      dividers_[i]->Set(gaps[i]);
    }
    backdrop_->SetBoundsRect(area_);
  }

  // A tile was clicked: its tab becomes the active one. Later, not from
  // inside the page's own focus change.
  void OnPaneFocused(TilePane* pane) {
    content::WebContents* contents = pane->web_contents();
    if (!contents) {
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&Tiles::Activate, weak_factory_.GetWeakPtr(),
                                  contents->GetWeakPtr()));
  }

  void Activate(base::WeakPtr<content::WebContents> contents) {
    if (!contents || !host_) {
      return;
    }
    TabStripModel* model = browser_->GetTabStripModel();
    const int index = model->GetIndexOfWebContents(contents.get());
    if (index == TabStripModel::kNoTab) {
      return;
    }
    if (index != model->active_index()) {
      model->ActivateTabAt(
          index, TabStripUserGestureDetails(
                     TabStripUserGestureDetails::GestureType::kMouse));
    }
    // Its page moved to Chromium's own view on the way; the click meant it.
    if (contents) {
      contents->Focus();
    }
  }

  // A gap was dragged by `pixels`.
  void OnDividerDragged(size_t at, bool sideways, int pixels) {
    if (!host_ || shown_ < 0 || shown_ >= static_cast<int>(sets_.size())) {
      return;
    }
    TileSet& set = sets_[shown_];
    if (at >= set.at.size()) {
      return;
    }
    const bool grid = set.layout == TileLayout::kGrid && set.tabs.size() > 2;
    const int pieces = grid ? 2 : static_cast<int>(set.tabs.size());
    gfx::Rect inner = area_;
    inner.Inset(kEdge);
    const int usable =
        (sideways ? inner.width() : inner.height()) - kGap * (pieces - 1);
    if (usable <= 2 * kMinTile) {
      return;
    }
    const double least = static_cast<double>(kMinTile) / usable;
    double low = least;
    double high = 1.0 - least;
    if (!grid) {
      low = (at > 0 ? set.at[at - 1] : 0.0) + least;
      high = (at + 1 < set.at.size() ? set.at[at + 1] : 1.0) - least;
    }
    if (low > high) {
      return;
    }
    set.at[at] = std::clamp(set.at[at] + static_cast<double>(pixels) / usable,
                            low, high);
    SetBounds();
    host_->InvalidateLayout();
    // To the session file once the dragging settles.
    save_timer_.Start(FROM_HERE, base::Seconds(1), this, &Tiles::Save);
  }

  // Writes the tiles to the session file if they changed. A window that is
  // closing is no longer written to, so its tiles stay in the file as they
  // were when its tabs start to go.
  void Save() {
    const std::string spec = Spec();
    if (spec == saved_) {
      return;
    }
    saved_ = spec;
    if (SessionService* session =
            SessionServiceFactory::GetForProfileIfExisting(
                browser_->GetProfile())) {
      session->AddWindowExtraData(browser_->GetSessionID(), kTilesExtraDataKey,
                                  spec);
    }
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  raw_ptr<views::Widget> widget_;
  raw_ptr<MultiContentsView> host_;
  raw_ptr<views::View> backdrop_ = nullptr;
  raw_ptr<views::View> outline_ = nullptr;
  std::vector<raw_ptr<TilePane>> panes_;
  std::vector<raw_ptr<TileDivider>> dividers_;
  // The pane of each tile of the set on screen; none for the active tab's.
  std::vector<raw_ptr<TilePane>> pane_of_;
  std::vector<TileSet> sets_;
  // The set on screen: its place in `sets_`, or -1.
  int shown_ = -1;
  // What MultiContentsView last had for the active tab's page.
  gfx::Rect area_;
  // What the session file has for this window's tiles.
  std::string saved_;
  base::OneShotTimer save_timer_;
  base::CallbackListSubscription did_close_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
  base::WeakPtrFactory<Tiles> weak_factory_{this};
};

Tiles* TilesOf(BrowserWindowInterface* browser) {
  const auto it = All().find(browser);
  return it == All().end() ? nullptr : it->second.get();
}

// "Tile" on a tab's menu.
class TileMenu : public ui::SimpleMenuModel,
                 public ui::SimpleMenuModel::Delegate {
 public:
  enum Command { kColumns = 1, kRows = 2, kGrid = 3, kUntile = 4 };

  TileMenu(Tiles* tiles, tabs::TabInterface* tab)
      : ui::SimpleMenuModel(this),
        tiles_(tiles->GetWeakPtr()),
        tab_(tab->GetWeakPtr()) {
    AddItem(kColumns, u"Side by side");
    AddItem(kRows, u"One above the other");
    AddItem(kGrid, u"Grid");
    AddSeparator(ui::NORMAL_SEPARATOR);
    AddItem(kUntile, u"Back to separate tabs");
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command_id) const override {
    if (!tiles_ || !tab_) {
      return false;
    }
    if (command_id == kUntile) {
      return tiles_->SetOf(tab_.get()) >= 0;
    }
    const size_t count = tiles_->Targets(tab_.get()).size();
    return count >= 2 && count <= kMaxTiles;
  }

  void ExecuteCommand(int command_id, int event_flags) override {
    if (!tiles_ || !tab_) {
      return;
    }
    if (command_id == kUntile) {
      tiles_->Untile(tab_.get());
      return;
    }
    tiles_->Tile(tiles_->Targets(tab_.get()),
                 command_id == kRows   ? TileLayout::kRows
                 : command_id == kGrid ? TileLayout::kGrid
                                       : TileLayout::kColumns);
  }

 private:
  base::WeakPtr<Tiles> tiles_;
  base::WeakPtr<tabs::TabInterface> tab_;
};

}  // namespace

void AttachTiles(BrowserWindowInterface* browser) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !browser->GetProfile() || All().contains(browser)) {
    return;
  }
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!browser_view || !browser_view->GetWidget() ||
      !browser_view->multi_contents_view()) {
    return;
  }
  All().emplace(browser, std::make_unique<Tiles>(
                             browser, browser_view->GetWidget(),
                             browser_view->multi_contents_view()));
}

bool TileTabs(BrowserWindowInterface* browser,
              const std::vector<tabs::TabInterface*>& tabs,
              TileLayout layout) {
  Tiles* tiles = TilesOf(browser);
  if (!tiles || tabs.size() < 2 || tabs.size() > kMaxTiles) {
    return false;
  }
  tiles->Tile(tabs, layout);
  return true;
}

void UntileAll(BrowserWindowInterface* browser) {
  if (Tiles* tiles = TilesOf(browser)) {
    tiles->Clear();
  }
}

bool TileWithKeys(BrowserWindowInterface* browser, TileLayout layout) {
  Tiles* tiles = TilesOf(browser);
  if (!tiles) {
    return false;
  }
  const std::vector<tabs::TabInterface*> selected =
      SelectedTabs(browser->GetTabStripModel());
  const size_t least = layout == TileLayout::kGrid ? 2 : 3;
  if (selected.size() >= least && selected.size() <= kMaxTiles) {
    tiles->Tile(selected, layout);
    return true;
  }
  return tiles->Arrange(layout);
}

bool UntileActiveTab(BrowserWindowInterface* browser) {
  Tiles* tiles = TilesOf(browser);
  return tiles && tiles->Untile(browser->GetTabStripModel()->GetActiveTab());
}

std::unique_ptr<ui::SimpleMenuModel> TileMenuForTab(
    BrowserWindowInterface* browser,
    tabs::TabHandle tab) {
  Tiles* tiles = TilesOf(browser);
  if (!tiles || !tab.Get()) {
    return nullptr;
  }
  return std::make_unique<TileMenu>(tiles, tab.Get());
}

// Session restore has brought a profile's windows and tabs back.
void OnSessionRestored(Profile* profile, int tabs_restored) {
  std::map<BrowserWindowInterface*, std::string> pending;
  pending.swap(Pending());
  for (const auto& [browser, spec] : pending) {
    // Only looked up, not used, until it is known to be a living window.
    Tiles* tiles = TilesOf(browser);
    if (!tiles) {
      continue;
    }
    if (tiles->profile() != profile) {
      Pending()[browser] = spec;
      continue;
    }
    tiles->Restore(spec);
  }
}

void TilesWindowRestored(
    BrowserWindowInterface* browser,
    const std::map<std::string, std::string>& extra_data) {
  const auto it = extra_data.find(kTilesExtraDataKey);
  if (!browser || it == extra_data.end() || it->second.empty()) {
    return;
  }
  Pending()[browser] = it->second;
  static base::NoDestructor<base::CallbackListSubscription> restored(
      SessionRestore::RegisterOnSessionRestoredCallback(
          base::BindRepeating(&OnSessionRestored)));
}

std::unique_ptr<sessions::SessionCommand> TilesSessionCommand(
    BrowserWindowInterface* browser) {
  // Tiles still waiting for their tabs are the ones to keep.
  std::string spec;
  if (const auto it = Pending().find(browser); it != Pending().end()) {
    spec = it->second;
  } else if (Tiles* tiles = TilesOf(browser)) {
    spec = tiles->Spec();
  }
  if (spec.empty()) {
    return nullptr;
  }
  return sessions::CreateAddWindowExtraDataCommand(browser->GetSessionID(),
                                                   kTilesExtraDataKey, spec);
}

void ReleaseTile(content::WebContents* contents) {
  if (!contents) {
    return;
  }
  for (const auto& [browser, tiles] : All()) {
    tiles->Release(contents);
  }
}

gfx::Rect TileCell(const views::View* multi_contents_view,
                   const gfx::Size& size,
                   const gfx::Rect& rect) {
  for (const auto& [browser, tiles] : All()) {
    if (tiles->host() == multi_contents_view) {
      return tiles->CellFor(size, rect);
    }
  }
  return rect;
}

}  // namespace mast
