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
#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/tabs/tab_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/browser/ui/views/tabs/dragging/drag_session_data.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_context.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_target.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_service_commands.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "content/public/browser/web_contents.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_tile_hooks.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/cursor/cursor.h"
#include "ui/base/cursor/mojom/cursor_type.mojom-shared.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_id.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#endif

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
// The strip on top of each tile: its page's title, and "Untile".
constexpr int kHeader = 24;
// A tab dragged over the page. How near an edge, as a share of the page,
// counts as that side; how long the pointer rests there before the place the
// tab would land lights up; and how see-through the window being dragged is
// while it does (of 255), so what is under it shows.
constexpr double kDropBand = 0.28;
constexpr base::TimeDelta kDropDelay = base::Milliseconds(180);
constexpr int kDraggedWindowAlpha = 70;
// Deck's cobalt.
constexpr SkColor kDropColor = SkColorSetRGB(0x24, 0x47, 0xC8);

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

// How `set` is laid out in fact: two tiles as a grid are two columns.
TileLayout Shape(const TileSet& set) {
  return set.layout == TileLayout::kGrid && set.tabs.size() <= 2
             ? TileLayout::kColumns
             : set.layout;
}

// `set` is `before` with a tile more or a tile less: its gaps, so that the
// tiles that stay keep the sizes they were given as far as the new
// arrangement has a place for them. Where it has none, every tile the same
// size. `set`'s tabs are in the order they are shown in.
//  - Columns stay columns, rows stay rows: the tiles that stay keep their
//    shares of what a new tile leaves, or share out what a gone tile left.
//  - A grid stays a grid (three tiles and four): both gaps stay.
//  - Two side by side get a third below them: the gap between the two stays.
//  - Two, one above the other, get a third beside the upper one: the gap
//    between the rows stays.
//  - A grid down to the two tiles of one row: the gap between them stays.
void Carry(const TileSet& before, TileSet* set) {
  Even(set);
  const size_t count = set->tabs.size();
  const size_t count_before = before.tabs.size();
  if (count < 2 || count_before < 2) {
    return;
  }
  const TileLayout was = Shape(before);
  const TileLayout now = Shape(*set);
  const auto place_before = [&](const tabs::TabHandle& handle) {
    const auto it = std::ranges::find(before.tabs, handle);
    return it == before.tabs.end()
               ? -1
               : static_cast<int>(it - before.tabs.begin());
  };
  if (was == TileLayout::kGrid && now == TileLayout::kGrid) {
    if (before.at.size() == 2) {
      set->at = before.at;
    }
    return;
  }
  if (now == TileLayout::kGrid) {
    if (count_before != 2 || count != 3 || before.at.size() != 1) {
      return;
    }
    if (was == TileLayout::kColumns && set->tabs[0] == before.tabs[0] &&
        set->tabs[1] == before.tabs[1]) {
      set->at[0] = before.at[0];
    } else if (was == TileLayout::kRows && set->tabs[2] == before.tabs[1] &&
               (set->tabs[0] == before.tabs[0] ||
                set->tabs[1] == before.tabs[0])) {
      set->at[1] = before.at[0];
    }
    return;
  }
  if (was == TileLayout::kGrid) {
    if (now == TileLayout::kColumns && count == 2 && before.at.size() == 2) {
      const int first = place_before(set->tabs[0]);
      const int second = place_before(set->tabs[1]);
      if ((first == 0 && second == 1) || (first == 2 && second == 3)) {
        set->at = {before.at[0]};
      }
    }
    return;
  }
  if (was != now || before.at.size() + 1 != count_before) {
    return;
  }
  // A line stays a line. What each tile had of it.
  std::vector<double> had;
  double from = 0.0;
  for (size_t i = 0; i < count_before; ++i) {
    const double to = i < before.at.size() ? before.at[i] : 1.0;
    had.push_back(std::max(0.0, to - from));
    from = to;
  }
  std::vector<double> share(count, -1.0);
  double kept = 0.0;
  size_t fresh = 0;
  for (size_t i = 0; i < count; ++i) {
    const int place = place_before(set->tabs[i]);
    if (place < 0) {
      ++fresh;
    } else {
      share[i] = had[place];
      kept += share[i];
    }
  }
  if (fresh == count || kept <= 0.0) {
    return;
  }
  // A new tile gets what an even tile would; the others share the rest as
  // they shared the whole. None ends up under half an even tile.
  const double even = 1.0 / count;
  const double rest = 1.0 - even * fresh;
  double total = 0.0;
  for (double& one : share) {
    one = std::max(one < 0.0 ? even : one / kept * rest, even / 2);
    total += one;
  }
  set->at.clear();
  double sum = 0.0;
  for (size_t i = 0; i + 1 < count; ++i) {
    sum += share[i] / total;
    set->at.push_back(sum);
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

// The part of a tile's cell its page gets: all of it but the header.
gfx::Rect PageOf(gfx::Rect cell) {
  cell.Inset(gfx::Insets::TLBR(std::min(kHeader, cell.height()), 0, 0, 0));
  return cell;
}

// Where a dragged tab would land: the tabs it would be tiled with, how they
// would all be laid out, its place among them, and the word for it.
struct Landing {
  std::vector<tabs::TabHandle> with;
  TileLayout layout = TileLayout::kColumns;
  size_t place = 0;
  std::u16string label;

  bool operator==(const Landing& other) const {
    return with == other.with && layout == other.layout &&
           place == other.place;
  }
};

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

// The strip on top of a tile: its page's title, and the way back to an
// ordinary tab.
class TileHeader : public views::View {
  METADATA_HEADER(TileHeader, views::View)

 public:
  using Asked = base::RepeatingCallback<void(TileHeader*)>;

  TileHeader(Asked pressed, Asked untile) : pressed_(std::move(pressed)) {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetVisible(false);
    SetBackground(views::CreateSolidBackground(kColorToolbar));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal,
        gfx::Insets::TLBR(0, 8, 0, 2), 6));
    layout->set_cross_axis_alignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    title_ = AddChildView(std::make_unique<views::Label>());
    title_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    title_->SetElideBehavior(gfx::ELIDE_TAIL);
    title_->SetCanProcessEventsWithinSubtree(false);
    layout->SetFlexForView(title_, 1);
    button_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(std::move(untile), base::Unretained(this)),
        u"Untile"));
    button_->SetTooltipText(u"Back to a normal tab");
    button_->SetEnabledTextColors(ui::kColorLabelForegroundSecondary);
    button_->SetTextColor(views::Button::STATE_HOVERED,
                          ui::kColorLabelForeground);
    button_->SetTextColor(views::Button::STATE_PRESSED,
                          ui::kColorLabelForeground);
    button_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 6)));
    button_->SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
  }

  // `in_use`: this is the tile the address bar speaks for.
  void SetTitle(const std::u16string& title, bool in_use) {
    title_->SetText(title);
    title_->SetEnabledColor(in_use ? ui::kColorLabelForeground
                                   : ui::kColorLabelForegroundSecondary);
  }

  // views::View: a click on the strip is a click in the tile.
  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton()) {
      pressed_.Run(this);
    }
    return true;
  }

 private:
  Asked pressed_;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::LabelButton> button_ = nullptr;
};

BEGIN_METADATA(TileHeader)
END_METADATA

// Where a tab being dragged over the page would land, drawn over the page.
class TileDropZone : public views::View {
  METADATA_HEADER(TileDropZone, views::View)

 public:
  TileDropZone() {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetCanProcessEventsWithinSubtree(false);
    // Its own layer, so it is drawn over the pages.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetLayoutManager(std::make_unique<views::FillLayout>());
    label_ = AddChildView(std::make_unique<views::Label>());
    label_->SetAutoColorReadabilityEnabled(false);
    label_->SetSubpixelRenderingEnabled(false);
    label_->SetEnabledColor(SK_ColorWHITE);
    label_->SetFontList(label_->font_list().DeriveWithSizeDelta(5).DeriveWithWeight(
        gfx::Font::Weight::SEMIBOLD));
    SetVisible(false);
  }

  void Show(const gfx::Rect& bounds, const std::u16string& text) {
    label_->SetText(text);
    SetBoundsRect(bounds);
    SetVisible(true);
    SchedulePaint();
  }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    gfx::RectF inside(GetLocalBounds());
    inside.Inset(2.0f);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kFill_Style);
    flags.setColor(SkColorSetA(kDropColor, 0x80));
    canvas->DrawRoundRect(inside, 10.0f, flags);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(2.0f);
    flags.setColor(SkColorSetA(kDropColor, 0xF0));
    canvas->DrawRoundRect(inside, 10.0f, flags);
  }

 private:
  raw_ptr<views::Label> label_ = nullptr;
};

BEGIN_METADATA(TileDropZone)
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
class Tiles : public TabStripModelObserver,
              public views::WidgetObserver,
              public TabDragTarget {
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
  ~Tiles() override { will_destroy_.Notify(); }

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
    // The tiles two or more of them were in are the tiles that grow (or
    // shrink) into the new ones: their sizes are carried over.
    std::optional<TileSet> grown;
    size_t most = 1;
    for (TileSet& set : sets_) {
      const TileSet before = set;
      std::erase_if(set.tabs, [&](const tabs::TabHandle& handle) {
        return std::ranges::contains(handles, handle);
      });
      const size_t taken = before.tabs.size() - set.tabs.size();
      if (taken == 0) {
        continue;
      }
      if (taken > most) {
        most = taken;
        grown = before;
      }
      Carry(before, &set);
    }
    TileSet set;
    set.tabs = handles;
    // In tab strip order, which is the order they are shown in.
    std::ranges::sort(set.tabs, {}, [&](const tabs::TabHandle& handle) {
      return model->GetIndexOfTab(handle.Get());
    });
    set.layout = layout;
    if (grown) {
      Carry(*grown, &set);
    } else {
      Even(&set);
    }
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

  // `tab` leaves its tiles and is an ordinary tab again. Two tiles down to
  // one are no tiles. False if it isn't tiled.
  bool TakeOut(const tabs::TabInterface* tab) {
    const int set = SetOf(tab);
    if (set < 0) {
      return false;
    }
    const TileSet before = sets_[set];
    std::erase_if(sets_[set].tabs, [&](const tabs::TabHandle& handle) {
      return handle.Get() == tab;
    });
    Carry(before, &sets_[set]);
    Update();
    return true;
  }

  void Clear() {
    sets_.clear();
    Update();
  }

  // A tab is being dragged over this window at `point_in_screen`, outside the
  // tab strip. Over the page it is this window's tiles' to take.
  TabDragTarget* DropTargetAt(const gfx::Point& point_in_screen) {
    if (!host_ || !widget_ || PageIsFullscreen() ||
        !browser_->GetProfile()->GetPrefs()->GetBoolean(kDragToArrangePref)) {
      return nullptr;
    }
    return host_->GetBoundsInScreen().Contains(point_in_screen) ? this
                                                                : nullptr;
  }

  // TabDragTarget:
  void OnTabDragEntered() override {}
  TabDragContext* OnTabDragUpdated(TabDragTarget::DragController& controller,
                                   const gfx::Point& point_in_screen) override {
    std::optional<Landing> landing = LandingAt(controller, point_in_screen);
    if (!landing) {
      HideDrop();
    } else if (!(drop_ && *drop_ == *landing) &&
               !(waiting_ && *waiting_ == *landing)) {
      // Somewhere new. It lights up once the pointer has rested there, so a
      // tab on its way out of the window doesn't flash the top of the page.
      HideDrop();
      RememberDraggedWindow(controller);
      waiting_ = std::move(landing);
      drop_timer_.Start(FROM_HERE, kDropDelay, this, &Tiles::ShowDrop);
    }
    // The tab stays in its own window while it is dragged.
    return nullptr;
  }
  void OnTabDragExited(const gfx::Point& point_in_screen) override {
    HideDrop();
  }
  void OnTabDragEnded() override { HideDrop(); }
  bool CanDropTab() override { return drop_.has_value(); }
  void HandleTabDrop(TabDragTarget::DragController& controller) override {
    const std::optional<Landing> landing = drop_;
    HideDrop();
    if (!landing || !host_) {
      return;
    }
    TabStripModel* model = browser_->GetTabStripModel();
    // The tabs it lands among, as they stand now.
    std::vector<tabs::TabInterface*> with;
    for (const tabs::TabHandle& handle : landing->with) {
      tabs::TabInterface* tab = handle.Get();
      if (tab && model->GetIndexOfTab(tab) != TabStripModel::kNoTab) {
        with.push_back(tab);
      }
    }
    std::unique_ptr<tabs::TabModel> dragged =
        controller.DetachTabAtForInsertion(
            controller.GetSessionData().source_view_index_);
    if (!dragged) {
      return;
    }
    if (with.empty()) {
      // Nothing left to tile it with: it is this window's newest tab.
      model->ActivateTabAt(model->InsertDetachedTabAt(
          model->count(), std::move(dragged), AddTabTypes::ADD_NONE));
      return;
    }
    // Tiles are shown in tab strip order, so its place in the tab strip is
    // its place among them: before the tab it lands in front of, or after
    // the last. It is pinned, and in a stack, as that tab is.
    const bool last = landing->place >= with.size();
    tabs::TabInterface* beside = last ? with.back() : with[landing->place];
    const bool pinned = beside->IsPinned();
    const int at = model->InsertDetachedTabAt(
        model->GetIndexOfTab(beside) + (last ? 1 : 0), std::move(dragged),
        pinned ? AddTabTypes::ADD_PINNED : AddTabTypes::ADD_NONE,
        pinned ? std::nullopt : beside->GetGroup());
    with.push_back(model->GetTabAtIndex(at));
    Tile(with, landing->layout);
    model->ActivateTabAt(
        at, TabStripUserGestureDetails(
                TabStripUserGestureDetails::GestureType::kMouse));
  }
  base::CallbackListSubscription RegisterWillDestroyCallback(
      base::OnceClosure callback) override {
    return will_destroy_.Add(std::move(callback));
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
    if (host_ && size == host_->size()) {
      page_ = rect;
    }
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
    return PageOf(cells[it - set.tabs.begin()]);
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
  void OnTabChangedAt(tabs::TabInterface* tab,
                      TabChangeType change_type) override {
    SetTitles();
  }

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override {
    browser_->GetTabStripModel()->RemoveObserver(this);
    widget_observation_.Reset();
    // The views go with the window.
    pane_of_.clear();
    save_timer_.Stop();
    panes_.clear();
    dividers_.clear();
    headers_.clear();
    drop_timer_.Stop();
    waiting_.reset();
    drop_.reset();
    zone_ = nullptr;
    will_destroy_.Notify();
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
    for (size_t i = 0; i < kMaxTiles; ++i) {
      headers_.push_back(host_->AddChildView(std::make_unique<TileHeader>(
          base::BindRepeating(&Tiles::OnHeaderPressed,
                              weak_factory_.GetWeakPtr()),
          base::BindRepeating(&Tiles::OnHeaderUntile,
                              weak_factory_.GetWeakPtr()))));
    }
  }

  // Tabs that left the window or joined a split view of Chromium's leave
  // their tiles; a set down to one tab is no set; the rest follow the tab
  // strip's order.
  void Validate() {
    TabStripModel* model = browser_->GetTabStripModel();
    for (TileSet& set : sets_) {
      const TileSet before = set;
      std::erase_if(set.tabs, [&](const tabs::TabHandle& handle) {
        const tabs::TabInterface* tab = handle.Get();
        const int index =
            tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
        return index == TabStripModel::kNoTab ||
               model->GetSplitForTab(index).has_value();
      });
      std::ranges::sort(set.tabs, {}, [&](const tabs::TabHandle& handle) {
        return model->GetIndexOfTab(handle.Get());
      });
      // The tiles that stay keep their sizes.
      if (set.tabs.size() != before.tabs.size()) {
        Carry(before, &set);
      }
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
        for (TileHeader* header : headers_) {
          header->SetVisible(false);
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
    for (size_t i = 0; i < headers_.size(); ++i) {
      headers_[i]->SetVisible(i < set.tabs.size());
    }
    SetTitles();
    backdrop_->SetVisible(true);
    outline_->SetVisible(true);
  }

  // Every tile's header says what its page is called.
  void SetTitles() {
    if (!host_ || shown_ < 0 || shown_ >= static_cast<int>(sets_.size())) {
      return;
    }
    const TileSet& set = sets_[shown_];
    const tabs::TabInterface* active =
        browser_->GetTabStripModel()->GetActiveTab();
    for (size_t i = 0; i < headers_.size() && i < set.tabs.size(); ++i) {
      const tabs::TabInterface* tab = set.tabs[i].Get();
      content::WebContents* contents = tab ? tab->GetContents() : nullptr;
      headers_[i]->SetTitle(contents ? contents->GetTitle() : std::u16string(),
                            tab == active);
    }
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
      for (TileHeader* header : headers_) {
        header->SetBoundsRect(gfx::Rect());
      }
      outline_->SetBoundsRect(gfx::Rect());
      backdrop_->SetBoundsRect(gfx::Rect());
      return;
    }
    const std::vector<gfx::Rect> cells = Cells(set, area_);
    const tabs::TabInterface* active =
        browser_->GetTabStripModel()->GetActiveTab();
    for (size_t i = 0; i < set.tabs.size(); ++i) {
      if (i < headers_.size()) {
        gfx::Rect strip = cells[i];
        strip.set_height(std::min(kHeader, strip.height()));
        headers_[i]->SetBoundsRect(strip);
      }
      if (pane_of_[i]) {
        pane_of_[i]->SetBoundsRect(PageOf(cells[i]));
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

  // The tab of the tile `header` sits on, if it is on screen.
  tabs::TabInterface* TabOf(const TileHeader* header) const {
    if (shown_ < 0 || shown_ >= static_cast<int>(sets_.size())) {
      return nullptr;
    }
    const TileSet& set = sets_[shown_];
    for (size_t i = 0; i < headers_.size() && i < set.tabs.size(); ++i) {
      if (headers_[i] == header) {
        return set.tabs[i].Get();
      }
    }
    return nullptr;
  }

  // A tile's header was clicked: like a click in the tile.
  void OnHeaderPressed(TileHeader* header) {
    tabs::TabInterface* tab = TabOf(header);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) {
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&Tiles::Activate, weak_factory_.GetWeakPtr(),
                                  contents->GetWeakPtr()));
  }

  // "Untile" on a tile: its tab is an ordinary tab again. Later, not from
  // inside the button's own click.
  void OnHeaderUntile(TileHeader* header) {
    tabs::TabInterface* tab = TabOf(header);
    if (!tab) {
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&Tiles::TakeOutLater,
                                  weak_factory_.GetWeakPtr(), tab->GetHandle()));
  }

  void TakeOutLater(tabs::TabHandle handle) {
    if (host_ && handle.Get()) {
      TakeOut(handle.Get());
    }
  }

  // Where the pages are: what MultiContentsView last gave the active tab.
  gfx::Rect PageRect() const {
    return page_.IsEmpty() && host_ ? host_->GetLocalBounds() : page_;
  }

  // Where the tab being dragged would land if it were let go at
  // `point_in_screen`: at an edge of the page, beside what is on screen now.
  // Nothing in the middle of the page (letting go there makes a window of it,
  // as ever), for more than one tab, or with four tiles on screen already.
  std::optional<Landing> LandingAt(TabDragTarget::DragController& controller,
                                   const gfx::Point& point_in_screen) const {
    if (!host_ || PageIsFullscreen()) {
      return std::nullopt;
    }
    const DragSessionData& data = controller.GetSessionData();
    if (data.num_dragging_tabs() != 1 || !data.dragging_groups.empty() ||
        data.source_view_index_ >= data.tab_drag_data_.size()) {
      return std::nullopt;
    }
    TabStripModel* model = browser_->GetTabStripModel();
    content::WebContents* dragged = data.source_dragged_contents();
    // Still one of this window's tabs: it hasn't been pulled out yet.
    if (!dragged ||
        model->GetIndexOfWebContents(dragged) != TabStripModel::kNoTab) {
      return std::nullopt;
    }
    tabs::TabInterface* active = model->GetActiveTab();
    if (!active) {
      return std::nullopt;
    }

    // What is on screen now, and how it is laid out.
    Landing landing;
    TileLayout now = TileLayout::kColumns;
    const int set = SetOf(active);
    if (set >= 0) {
      landing.with = sets_[set].tabs;
      now = sets_[set].layout;
    } else if (const std::optional<split_tabs::SplitTabId> split =
                   model->GetSplitForTab(model->active_index())) {
      const split_tabs::SplitTabData* split_data = model->GetSplitData(*split);
      if (!split_data) {
        return std::nullopt;
      }
      for (tabs::TabInterface* tab : split_data->ListTabs()) {
        landing.with.push_back(tab->GetHandle());
      }
      now = split_data->visual_data()->split_layout() ==
                    split_tabs::SplitTabLayout::kStacked
                ? TileLayout::kRows
                : TileLayout::kColumns;
    } else {
      landing.with.push_back(active->GetHandle());
    }
    const size_t count = landing.with.size();
    if (count < 1 || count >= kMaxTiles) {
      return std::nullopt;
    }
    if (now == TileLayout::kGrid && count == 2) {
      now = TileLayout::kColumns;
    }

    // Which edge of the page the pointer is at.
    const gfx::Rect page = PageRect();
    const gfx::Point point =
        views::View::ConvertPointFromScreen(host_, point_in_screen);
    if (page.width() < 2 * kMinTile || page.height() < 2 * kMinTile ||
        !page.Contains(point)) {
      return std::nullopt;
    }
    const double x = static_cast<double>(point.x() - page.x()) / page.width();
    const double y = static_cast<double>(point.y() - page.y()) / page.height();
    const double nearest = std::min({x, 1.0 - x, y, 1.0 - y});
    if (nearest > kDropBand) {
      return std::nullopt;
    }
    const bool left = nearest == x;
    const bool right = !left && nearest == 1.0 - x;
    const bool top = !left && !right && nearest == y;
    const bool sideways = left || right;

    if (count == 1 || (sideways && now == TileLayout::kColumns) ||
        (!sideways && now == TileLayout::kRows)) {
      // One more in the line: at its start or its end.
      landing.layout = sideways ? TileLayout::kColumns : TileLayout::kRows;
      landing.place = left || top ? 0 : count;
      landing.label = left    ? u"Left"
                      : right ? u"Right"
                      : top   ? u"Top"
                              : u"Bottom";
      return landing;
    }
    // Across the line, or into a grid: a grid, and the corner nearest the
    // pointer. Three in a grid are two on top and one below.
    landing.layout = TileLayout::kGrid;
    if (count == 2) {
      landing.place = left ? 0 : right ? 1 : top ? (x < 0.5 ? 0 : 1) : 2;
    } else {
      landing.place = left    ? (y < 0.5 ? 0 : 2)
                      : right ? (y < 0.5 ? 1 : 3)
                      : top   ? (x < 0.5 ? 0 : 1)
                              : (x < 0.5 ? 2 : 3);
    }
    landing.label = landing.place == 0   ? u"Top left"
                    : landing.place == 1 ? u"Top right"
                    : count == 2         ? u"Bottom"
                    : landing.place == 2 ? u"Bottom left"
                                         : u"Bottom right";
    return landing;
  }

  // The pointer has rested: light up where the tab would land.
  void ShowDrop() {
    if (!host_ || !waiting_) {
      return;
    }
    drop_ = std::move(waiting_);
    waiting_.reset();
    // The tiles as they would be: the dragged tab, which is no tab of this
    // window yet, at its place among the others, and the others the sizes
    // they would keep.
    TileSet set;
    set.tabs = drop_->with;
    set.tabs.insert(
        set.tabs.begin() + std::min(drop_->place, set.tabs.size()),
        tabs::TabHandle());
    set.layout = drop_->layout;
    const int from =
        drop_->with.empty() ? -1 : SetOf(drop_->with.front().Get());
    if (from >= 0) {
      Carry(sets_[from], &set);
    } else {
      Even(&set);
    }
    const std::vector<gfx::Rect> cells = Cells(set, PageRect());
    if (drop_->place >= cells.size()) {
      drop_.reset();
      return;
    }
    if (!zone_) {
      zone_ = host_->AddChildView(std::make_unique<TileDropZone>());
    }
    // Over the pages, which may have been added since.
    host_->ReorderChildView(zone_, host_->children().size());
    zone_->Show(cells[drop_->place], drop_->label);
    FadeDraggedWindow(true);
  }

  void HideDrop() {
    drop_timer_.Stop();
    waiting_.reset();
    drop_.reset();
    if (zone_) {
      zone_->SetVisible(false);
    }
    FadeDraggedWindow(false);
  }

  // The window the tab is being dragged in, which is on top of this one.
  void RememberDraggedWindow(TabDragTarget::DragController& controller) {
#if BUILDFLAG(IS_WIN)
    dragged_window_ = nullptr;
    const TabDragContext* context = controller.GetAttachedContext();
    const views::Widget* widget = context ? context->GetWidget() : nullptr;
    if (!widget || widget == widget_) {
      return;
    }
    aura::Window* window = widget->GetNativeWindow();
    if (window && window->GetHost()) {
      dragged_window_ = window->GetHost()->GetAcceleratedWidget();
    }
#endif
  }

  // See-through while a place to land is lit, so the place shows; itself
  // again after.
  void FadeDraggedWindow(bool fade) {
#if BUILDFLAG(IS_WIN)
    if (fade == faded_) {
      return;
    }
    faded_ = fade;
    if (!dragged_window_ || !::IsWindow(dragged_window_)) {
      faded_ = false;
      return;
    }
    const LONG_PTR style = ::GetWindowLongPtr(dragged_window_, GWL_EXSTYLE);
    if (fade) {
      made_layered_ = !(style & WS_EX_LAYERED);
      if (made_layered_) {
        ::SetWindowLongPtr(dragged_window_, GWL_EXSTYLE,
                           style | WS_EX_LAYERED);
      }
      ::SetLayeredWindowAttributes(dragged_window_, 0, kDraggedWindowAlpha,
                                   LWA_ALPHA);
    } else {
      ::SetLayeredWindowAttributes(dragged_window_, 0, 255, LWA_ALPHA);
      if (made_layered_) {
        ::SetWindowLongPtr(dragged_window_, GWL_EXSTYLE,
                           style & ~WS_EX_LAYERED);
      }
    }
#endif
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
  // One per tile of the set on screen, in its order.
  std::vector<raw_ptr<TileHeader>> headers_;
  // A tab dragged over the page: where it would land once the pointer has
  // rested (`waiting_`), and where it would land now, lit up (`drop_`).
  raw_ptr<TileDropZone> zone_ = nullptr;
  std::optional<Landing> waiting_;
  std::optional<Landing> drop_;
  base::OneShotTimer drop_timer_;
  base::OnceClosureList will_destroy_;
#if BUILDFLAG(IS_WIN)
  HWND dragged_window_ = nullptr;
  bool faded_ = false;
  bool made_layered_ = false;
#endif
  // The pane of each tile of the set on screen; none for the active tab's.
  std::vector<raw_ptr<TilePane>> pane_of_;
  std::vector<TileSet> sets_;
  // The set on screen: its place in `sets_`, or -1.
  int shown_ = -1;
  // What MultiContentsView last had for the active tab's page.
  gfx::Rect area_;
  // The same, also when no tiles are on screen.
  gfx::Rect page_;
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

TabDragTarget* TileDropTarget(BrowserView* browser_view,
                              const gfx::Point& point_in_screen) {
  if (!browser_view) {
    return nullptr;
  }
  for (const auto& [browser, tiles] : All()) {
    if (tiles->host() == browser_view->multi_contents_view()) {
      return tiles->DropTargetAt(point_in_screen);
    }
  }
  return nullptr;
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
