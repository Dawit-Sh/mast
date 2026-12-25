// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_connection_ring.h"

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "mast/browser/mast_connection.h"
#include "mast/browser/mast_prefs.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_animator.h"
#include "ui/compositor/scoped_layer_animation_settings.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_observer.h"
#include "ui/views/widget/widget.h"

namespace mast {

namespace {

// Gone is the colour of quiet text; back is green. Neither is near ember.
constexpr SkColor kGone = SkColorSetRGB(0xB6, 0xBA, 0xC2);
constexpr SkColor kBack = SkColorSetRGB(0x43, 0xD1, 0x8A);
constexpr SkColor kPill = SkColorSetARGB(0xF2, 0x16, 0x17, 0x1A);
constexpr SkColor kPillEdge = SkColorSetARGB(0x29, 0xFF, 0xFF, 0xFF);
constexpr SkColor kPillText = SkColorSetRGB(0xEC, 0xED, 0xEF);

constexpr float kLine = 2.0f;     // the ring itself
constexpr int kGlowSteps = 9;     // the soft edge inside it
constexpr float kGlowStep = 1.5f;
constexpr int kCorner = 8;        // a window's corners on Windows 11
constexpr int kPillHeight = 30;
constexpr int kPillPad = 14;
constexpr int kPillDot = 7;
constexpr int kPillGap = 8;
constexpr int kPillFromBottom = 28;

constexpr base::TimeDelta kIn = base::Milliseconds(280);
constexpr base::TimeDelta kOut = base::Milliseconds(560);
// "No connection" steps back after this; the ring stays while it is gone.
constexpr base::TimeDelta kGoneWordsStay = base::Seconds(5);
// How long "Back online" shows.
constexpr base::TimeDelta kBackStays = base::Milliseconds(2400);

bool RingOn() {
  PrefService* local =
      g_browser_process ? g_browser_process->local_state() : nullptr;
  return !local || !local->FindPreference(kConnectionRingPref) ||
         local->GetBoolean(kConnectionRingPref);
}

int g_showing = 0;

// The compositor fades `view`'s layer; nothing is painted again.
void Fade(views::View* view, float opacity, base::TimeDelta time) {
  ui::Layer* layer = view->layer();
  if (!layer) {
    return;
  }
  ui::ScopedLayerAnimationSettings settings(layer->GetAnimator());
  settings.SetTransitionDuration(
      gfx::Animation::ShouldRenderRichAnimation() ? time : base::TimeDelta());
  settings.SetTweenType(opacity > 0 ? gfx::Tween::EASE_OUT
                                    : gfx::Tween::EASE_IN_OUT);
  settings.SetPreemptionStrategy(
      ui::LayerAnimator::IMMEDIATELY_ANIMATE_TO_NEW_TARGET);
  layer->SetOpacity(opacity);
}

// The words, in a small pill at the bottom of the window.
class Pill : public views::View {
  METADATA_HEADER(Pill, views::View)

 public:
  Pill() {
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetCanProcessEventsWithinSubtree(false);
  }

  void Set(bool online) {
    online_ = online;
    SchedulePaint();
  }

  std::u16string_view words() const {
    return online_ ? std::u16string_view(u"Back online")
                   : std::u16string_view(u"No connection");
  }

  gfx::Size Size() const {
    return gfx::Size(kPillPad + kPillDot + kPillGap +
                         gfx::Canvas::GetStringWidth(words(), font_) +
                         kPillPad,
                     kPillHeight);
  }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect bounds = GetLocalBounds();
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(kPill);
    canvas->DrawRoundRect(bounds, kPillHeight / 2, flags);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1);
    flags.setColor(kPillEdge);
    gfx::RectF edge(bounds);
    edge.Inset(0.5f);
    canvas->DrawRoundRect(edge, kPillHeight / 2.0f - 0.5f, flags);
    flags.setStyle(cc::PaintFlags::kFill_Style);
    flags.setColor(online_ ? kBack : kGone);
    canvas->DrawCircle(
        gfx::PointF(kPillPad + kPillDot / 2.0f, bounds.height() / 2.0f),
        kPillDot / 2.0f, flags);
    const int x = kPillPad + kPillDot + kPillGap;
    canvas->DrawStringRectWithFlags(
        words(), font_, kPillText,
        gfx::Rect(x, 0, bounds.width() - x - kPillPad, bounds.height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

 private:
  bool online_ = false;
  const gfx::FontList font_ =
      gfx::FontList().DeriveWithWeight(gfx::Font::Weight::MEDIUM);
};

BEGIN_METADATA(Pill)
END_METADATA

class Ring : public views::View,
             public views::ViewObserver,
             public MastConnection::Observer {
  METADATA_HEADER(Ring, views::View)

 public:
  explicit Ring(views::View* host) {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetCanProcessEventsWithinSubtree(false);
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetOpacity(0);
    SetVisible(false);
    pill_ = AddChildView(std::make_unique<Pill>());
    host_.Observe(host);
    connection_.Observe(&MastConnection::Get());
    if (!MastConnection::Get().online()) {
      OnConnectionChanged(false);
    }
  }
  Ring(const Ring&) = delete;
  Ring& operator=(const Ring&) = delete;
  ~Ring() override {
    if (GetVisible()) {
      --g_showing;
    }
  }

  // MastConnection::Observer:
  void OnConnectionChanged(bool online) override {
    if (!online) {
      if (!RingOn()) {
        return;
      }
      online_ = false;
      back_timer_.Stop();
      hide_timer_.Stop();
      pill_->Set(false);
      Fit();
      SchedulePaint();
      if (!GetVisible()) {
        ++g_showing;
        SetVisible(true);
      }
      pill_->layer()->SetOpacity(1);
      Fade(this, 1, kIn);
      words_timer_.Start(FROM_HERE, kGoneWordsStay,
                         base::BindOnce(&Fade, pill_.get(), 0.0f, kOut));
      Say();
      return;
    }
    if (!GetVisible() || online_) {
      return;  // it never showed as gone here
    }
    online_ = true;
    words_timer_.Stop();
    pill_->Set(true);
    Fit();
    SchedulePaint();
    Fade(pill_.get(), 1, kIn);
    Fade(this, 1, kIn);
    back_timer_.Start(FROM_HERE, kBackStays,
                      base::BindOnce(&Ring::Leave, base::Unretained(this)));
    Say();
  }

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* host) override { Fit(); }
  void OnViewIsDeleting(views::View* host) override { host_.Reset(); }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    const views::Widget* widget = GetWidget();
    const bool square =
        widget && (widget->IsMaximized() || widget->IsFullscreen());
    const float corner = square ? 0.0f : kCorner;
    const SkColor color = online_ ? kBack : kGone;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    // The soft edge: lines one inside the other, each fainter.
    flags.setStrokeWidth(kGlowStep);
    for (int i = kGlowSteps; i >= 1; --i) {
      const float depth = static_cast<float>(i) / (kGlowSteps + 1);
      flags.setColor(SkColorSetA(
          color,
          static_cast<int>((online_ ? 96 : 56) * (1 - depth) * (1 - depth))));
      gfx::RectF line(GetLocalBounds());
      line.Inset(kLine + (i - 0.5f) * kGlowStep);
      canvas->DrawRoundRect(
          line, std::max(0.0f, corner - kLine - i * kGlowStep), flags);
    }
    flags.setStrokeWidth(kLine);
    flags.setColor(SkColorSetA(color, online_ ? 255 : 210));
    gfx::RectF line(GetLocalBounds());
    line.Inset(kLine / 2);
    canvas->DrawRoundRect(line, std::max(0.0f, corner - kLine / 2), flags);
  }

  // Over the whole window, the words at the bottom in the middle.
  void Fit() {
    if (!parent()) {
      return;
    }
    SetBoundsRect(parent()->GetLocalBounds());
    const gfx::Size size = pill_->Size();
    pill_->SetBounds((width() - size.width()) / 2,
                     height() - kPillFromBottom - size.height(), size.width(),
                     size.height());
  }

 private:
  // For a screen reader.
  void Say() {
    if (GetWidget()) {
      GetViewAccessibility().AnnounceText(pill_->words());
    }
  }

  void Leave() {
    Fade(this, 0, kOut);
    hide_timer_.Start(FROM_HERE, kOut + base::Milliseconds(60),
                      base::BindOnce(
                          [](Ring* ring) {
                            if (ring->online_ && ring->GetVisible()) {
                              --g_showing;
                              ring->SetVisible(false);
                            }
                          },
                          base::Unretained(this)));
  }

  bool online_ = true;
  raw_ptr<Pill> pill_ = nullptr;
  base::OneShotTimer words_timer_;
  base::OneShotTimer back_timer_;
  base::OneShotTimer hide_timer_;
  base::ScopedObservation<views::View, views::ViewObserver> host_{this};
  base::ScopedObservation<MastConnection, MastConnection::Observer>
      connection_{this};
};

BEGIN_METADATA(Ring)
END_METADATA

}  // namespace

int ConnectionRingsShowing() {
  return g_showing;
}

void AttachConnectionRing(BrowserWindowInterface* browser) {
  BrowserView* view =
      browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view) {
    return;
  }
  MastConnection::Get().Start();
  // Last, so it is drawn over everything in the window.
  view->AddChildView(std::make_unique<Ring>(view))->Fit();
}

}  // namespace mast
