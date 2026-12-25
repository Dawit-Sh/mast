// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_stack_drag.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/tabs/dragging/drag_session_data.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_context.h"
#include "components/prefs/pref_service.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "mast/browser/mast_prefs.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/display/screen.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"

namespace mast {

namespace {

// How long the pointer rests before the tab under the dragged one lights up,
// and how far it may wander and still count as resting.
constexpr base::TimeDelta kRest = base::Milliseconds(350);
constexpr int kSlop = 6;
// How much of a tab the dragged one must cover for it to light up, and how
// much for it to stay lit.
constexpr double kLight = 0.30;
constexpr double kHold = 0.12;
// Deck's cobalt.
constexpr SkColor kColor = SkColorSetRGB(0x24, 0x47, 0xC8);

// The light on the tab the dragged one would be stacked with.
class StackLight : public views::View {
  METADATA_HEADER(StackLight, views::View)

 public:
  StackLight() {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetCanProcessEventsWithinSubtree(false);
    // Its own layer, so it is drawn over the tabs.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
  }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    gfx::RectF inside(GetLocalBounds());
    inside.Inset(1.5f);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kFill_Style);
    flags.setColor(SkColorSetA(kColor, 0x73));
    canvas->DrawRoundRect(inside, 8.0f, flags);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(2.0f);
    flags.setColor(SkColorSetA(kColor, 0xF0));
    canvas->DrawRoundRect(inside, 8.0f, flags);
  }
};

BEGIN_METADATA(StackLight)
END_METADATA

// The one drag there can be at a time.
struct Drag {
  // The tab strip the tabs are being dragged along.
  views::ViewTracker context;
  std::vector<base::WeakPtr<content::WebContents>> dragged;
  // What is lit: its view, and the light on it. A tab (`target`), or the name
  // of a stack (`group`).
  views::ViewTracker lit;
  tabs::TabHandle target;
  std::optional<tab_groups::TabGroupId> group;
  views::ViewTracker light;
  // Where the pointer began to rest, and where it last was.
  gfx::Point rest;
  gfx::Point last;
  base::OneShotTimer timer;
};

Drag& State() {
  static base::NoDestructor<Drag> drag;
  return *drag;
}

TabDragContext* ContextOf(Drag& drag) {
  return static_cast<TabDragContext*>(drag.context.view());
}

bool Far(const gfx::Point& a, const gfx::Point& b, int slop) {
  return std::abs(a.x() - b.x()) > slop || std::abs(a.y() - b.y()) > slop;
}

void Unlight(Drag& drag) {
  if (views::View* light = drag.light.view()) {
    if (light->parent()) {
      light->parent()->RemoveChildViewT(light);
    }
  }
  drag.light.SetView(nullptr);
  drag.lit.SetView(nullptr);
  drag.target = tabs::TabHandle();
  drag.group.reset();
}

void Reset(Drag& drag) {
  drag.timer.Stop();
  Unlight(drag);
  drag.context.SetView(nullptr);
  drag.dragged.clear();
}

// The tabs being dragged, in the screen.
gfx::Rect DraggedBounds(Drag& drag) {
  gfx::Rect all;
  TabDragContext* context = ContextOf(drag);
  for (const base::WeakPtr<content::WebContents>& contents : drag.dragged) {
    views::View* view =
        context && contents ? context->GetTabForContents(contents.get())
                            : nullptr;
    if (view) {
      all.Union(view->GetBoundsInScreen());
    }
  }
  return all;
}

// How much of `tab` the dragged tabs cover, of the smaller of the two.
double Covered(const gfx::Rect& dragged, const gfx::Rect& tab) {
  const int least = std::min(dragged.size().GetArea(), tab.size().GetArea());
  if (least <= 0) {
    return 0.0;
  }
  return static_cast<double>(
             gfx::IntersectRects(dragged, tab).size().GetArea()) /
         least;
}

bool IsDragged(const Drag& drag, const content::WebContents* contents) {
  return std::ranges::any_of(
      drag.dragged, [&](const base::WeakPtr<content::WebContents>& one) {
        return one.get() == contents;
      });
}

// A tab that can be in a stack: not pinned, not in a split view.
bool Stackable(TabStripModel* model, int index) {
  return index != TabStripModel::kNoTab && !model->IsTabPinned(index) &&
         !model->GetSplitForTab(index).has_value();
}

// The pointer has rested: light the tab, or the stack's name, the dragged tabs
// cover most, if they cover enough of one.
void OnRest() {
  Drag& drag = State();
  TabDragContext* context = ContextOf(drag);
  TabStripModel* model = context ? context->GetTabStripModel() : nullptr;
  if (!model || drag.lit.view()) {
    return;
  }
  const gfx::Rect dragged = DraggedBounds(drag);
  if (dragged.IsEmpty()) {
    return;
  }
  // Whether the dragged tabs are all in `group` already.
  const auto all_in = [&](const tab_groups::TabGroupId& group) {
    return std::ranges::all_of(
        drag.dragged, [&](const base::WeakPtr<content::WebContents>& one) {
          const int index = one ? model->GetIndexOfWebContents(one.get())
                                : TabStripModel::kNoTab;
          return index != TabStripModel::kNoTab &&
                 model->GetTabGroupForTab(index) == group;
        });
  };
  views::View* best = nullptr;
  int best_index = TabStripModel::kNoTab;
  std::optional<tab_groups::TabGroupId> best_group;
  double most = kLight;
  for (int i = 0; i < model->count(); ++i) {
    content::WebContents* contents = model->GetWebContentsAt(i);
    if (!contents || IsDragged(drag, contents) || !Stackable(model, i)) {
      continue;
    }
    views::View* view = context->GetTabForContents(contents);
    // A tab in a folded stack has no room on screen.
    if (!view || !view->GetVisible() || view->width() < 24) {
      continue;
    }
    const double covered = Covered(dragged, view->GetBoundsInScreen());
    if (covered >= most) {
      most = covered;
      best = view;
      best_index = i;
    }
  }
  // A stack's name, folded or open: the tabs would join that stack. A folded
  // stack has nothing else to hold a tab over.
  if (model->SupportsTabGroups() && model->group_model()) {
    for (const tab_groups::TabGroupId& group :
         model->group_model()->ListTabGroups()) {
      views::View* header = context->GetTabGroupHeader(group);
      if (!header || !header->GetVisible() || header->width() < 8 ||
          all_in(group)) {
        continue;
      }
      const double covered = Covered(dragged, header->GetBoundsInScreen());
      if (covered >= most) {
        most = covered;
        best = header;
        best_group = group;
      }
    }
  }
  if (!best) {
    return;
  }
  // Nothing to do if they are in the tab's stack already.
  if (!best_group) {
    const std::optional<tab_groups::TabGroupId> group =
        model->GetTabGroupForTab(best_index);
    if (group && all_in(*group)) {
      return;
    }
  }
  views::Widget* widget = context->GetWidget();
  views::View* root = widget ? widget->GetRootView() : nullptr;
  if (!root) {
    return;
  }
  gfx::Rect bounds = best->GetBoundsInScreen();
  bounds.Offset(-root->GetBoundsInScreen().OffsetFromOrigin());
  views::View* light = root->AddChildView(std::make_unique<StackLight>());
  light->SetBoundsRect(bounds);
  drag.light.SetView(light);
  drag.lit.SetView(best);
  drag.group = best_group;
  drag.target = best_group ? tabs::TabHandle()
                           : model->GetTabAtIndex(best_index)->GetHandle();
}

// Whether this drag may stack at all.
bool Allowed(TabDragContext* context, const DragSessionData& data) {
  TabStripModel* model = context->GetTabStripModel();
  if (!model || !model->SupportsTabGroups() || !model->profile() ||
      !model->profile()->GetPrefs()->GetBoolean(kDragToArrangePref)) {
    return false;
  }
  // A stack dragged by its name stays a stack of its own.
  if (data.group_header_drag_data_.has_value() ||
      !data.dragging_groups.empty() || data.tab_drag_data_.empty()) {
    return false;
  }
  for (const TabDragData& tab : data.tab_drag_data_) {
    if (tab.is_group_header || !tab.contents ||
        !Stackable(model, model->GetIndexOfWebContents(tab.contents))) {
      return false;
    }
  }
  return true;
}

// The tabs let go on the tab `target` join its stack, or make one with it;
// let go on the name of the stack `group`, they join that stack.
void Stack(std::vector<tabs::TabHandle> dragged,
           tabs::TabHandle target,
           std::optional<tab_groups::TabGroupId> group) {
  tabs::TabInterface* onto = target.Get();
  tabs::TabInterface* any = onto;
  for (const tabs::TabHandle& handle : dragged) {
    any = any ? any : handle.Get();
  }
  BrowserWindowInterface* browser =
      any ? any->GetBrowserWindowInterface() : nullptr;
  TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
  if (!model || !model->SupportsTabGroups() || !model->group_model()) {
    return;
  }
  int onto_index = TabStripModel::kNoTab;
  if (group) {
    if (!model->group_model()->ContainsTabGroup(*group)) {
      return;
    }
  } else {
    onto_index = onto ? model->GetIndexOfTab(onto) : TabStripModel::kNoTab;
    if (!Stackable(model, onto_index)) {
      return;
    }
    group = model->GetTabGroupForTab(onto_index);
  }
  std::vector<int> indices;
  for (const tabs::TabHandle& handle : dragged) {
    const tabs::TabInterface* tab = handle.Get();
    const int index = tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
    if (index != onto_index && Stackable(model, index) &&
        !(group && model->GetTabGroupForTab(index) == group)) {
      indices.push_back(index);
    }
  }
  if (indices.empty()) {
    return;
  }
  if (group) {
    std::ranges::sort(indices);
    model->AddToExistingGroup(indices, *group);
    // A tab that joined a folded stack is not left hidden in it.
    const TabGroup* stack = model->group_model()->GetTabGroup(*group);
    if (stack && stack->visual_data() && model->IsGroupCollapsed(*group)) {
      model->ChangeTabGroupVisuals(
          *group, tab_groups::TabGroupVisualData(stack->visual_data()->title(),
                                                 stack->visual_data()->color(),
                                                 /*is_collapsed=*/false));
    }
    return;
  }
  indices.push_back(onto_index);
  std::ranges::sort(indices);
  const tab_groups::TabGroupId made = model->AddToNewGroup(indices);
  // A new stack: its name and colour, there to set.
  model->OpenTabGroupEditor(made);
}

}  // namespace

bool StackDragHolds(TabDragContext* context,
                    const DragSessionData& data,
                    const gfx::Point& point_in_screen) {
  Drag& drag = State();
  if (!context || !Allowed(context, data)) {
    Reset(drag);
    return false;
  }
  const bool same_strip = drag.context.view() == context;
  drag.context.SetView(context);
  drag.dragged.clear();
  for (const TabDragData& tab : data.tab_drag_data_) {
    drag.dragged.push_back(tab.contents->GetWeakPtr());
  }
  drag.last = point_in_screen;

  if (views::View* lit = drag.lit.view()) {
    // Lit until the dragged tabs are all but off it.
    if (same_strip &&
        Covered(DraggedBounds(drag), lit->GetBoundsInScreen()) >= kHold) {
      return true;
    }
    Unlight(drag);
  }
  if (!same_strip || !drag.timer.IsRunning() ||
      Far(point_in_screen, drag.rest, kSlop)) {
    drag.rest = point_in_screen;
    drag.timer.Start(FROM_HERE, kRest, base::BindOnce(&OnRest));
  }
  return false;
}

void StackDragEnded(bool dropped) {
  Drag& drag = State();
  const bool lit = drag.lit.view() != nullptr;
  const tabs::TabHandle target = drag.target;
  const std::optional<tab_groups::TabGroupId> group = drag.group;
  const gfx::Point last = drag.last;
  std::vector<tabs::TabHandle> dragged;
  for (const base::WeakPtr<content::WebContents>& contents : drag.dragged) {
    tabs::TabInterface* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents.get())
                 : nullptr;
    if (tab) {
      dragged.push_back(tab->GetHandle());
    }
  }
  Reset(drag);
  if (!dropped || !lit || dragged.empty()) {
    return;
  }
  // Let go where the tab was lit, not somewhere the drag went after.
  if (Far(display::Screen::Get()->GetCursorScreenPoint(), last, 4 * kSlop)) {
    return;
  }
  // Once the drag has put everything down.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&Stack, std::move(dragged), target, group));
}

}  // namespace mast
