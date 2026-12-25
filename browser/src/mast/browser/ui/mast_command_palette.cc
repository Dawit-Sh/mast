// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_command_palette.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/common/referrer.h"
#include "mast/ui/color/mast_palette.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/accelerator_manager.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/scoped_layer_animation_settings.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/gfx/shadow_value.h"
#include "ui/gfx/skia_paint_util.h"
#include "ui/views/controls/native/native_view_host.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"

namespace mast {

namespace {

// The box, in DIPs. Around it the window keeps `kShadow` clear on every side,
// for the shadow.
constexpr int kWidth = 680;
constexpr int kHeight = 468;
constexpr int kShadow = 30;
constexpr int kRadius = 14;
// From the top of the window to the top of the box: under the toolbar, where
// the eye already is after Ctrl+T or Ctrl+L.
constexpr int kFromTop = 64;
// The narrowest window that still gets a box of its own width.
constexpr int kSideGap = 24;

constexpr base::TimeDelta kKeepLoaded = base::Minutes(2);
constexpr base::TimeDelta kFadeIn = base::Milliseconds(110);

SkColor BoxColor() {
  return palette::Current().chrome2;
}

// The window's only view: paints the box with its shadow and holds the page
// one pixel inside it, so the box's edge is drawn here once and the page
// never has to know about it.
class Panel : public views::View {
  METADATA_HEADER(Panel, views::View)

 public:
  explicit Panel(content::BrowserContext* context) {
    web_view_ = AddChildView(std::make_unique<views::WebView>(context));
    web_view_->holder()->SetNativeViewCornerRadii(
        gfx::RoundedCornersF(kRadius - 1));
  }
  Panel(const Panel&) = delete;
  Panel& operator=(const Panel&) = delete;
  ~Panel() override = default;

  views::WebView* web_view() { return web_view_; }

  // views::View:
  void Layout(PassKey) override {
    gfx::Rect box = GetLocalBounds();
    box.Inset(kShadow + 1);
    web_view_->SetBoundsRect(box);
  }

  void OnPaint(gfx::Canvas* canvas) override {
    gfx::RectF box(GetLocalBounds());
    box.Inset(kShadow);
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(BoxColor());
    fill.setLooper(gfx::CreateShadowDrawLooper(
        {gfx::ShadowValue(gfx::Vector2d(0, 12), 2 * kShadow - 8,
                          SkColorSetA(SK_ColorBLACK, 0x70)),
         gfx::ShadowValue(gfx::Vector2d(0, 1), 4,
                          SkColorSetA(SK_ColorBLACK, 0x50))}));
    canvas->DrawRoundRect(box, kRadius, fill);

    cc::PaintFlags edge;
    edge.setAntiAlias(true);
    edge.setStyle(cc::PaintFlags::kStroke_Style);
    edge.setStrokeWidth(1);
    edge.setColor(SkColorSetA(SK_ColorWHITE, 0x24));
    box.Inset(0.5f);
    canvas->DrawRoundRect(box, kRadius - 0.5f, edge);
  }

 private:
  raw_ptr<views::WebView> web_view_ = nullptr;
};

BEGIN_METADATA(Panel)
END_METADATA

// One window's palette: the keys, and while it is open (or was a moment ago)
// the page.
class Palette : public ui::AcceleratorTarget,
                public views::WidgetObserver,
                public content::WebContentsDelegate {
 public:
  Palette(BrowserWindowInterface* browser, views::Widget* host)
      : browser_(browser), host_(host) {
    host_observation_.Observe(host);
    if (views::FocusManager* focus = host->GetFocusManager()) {
      // Registered after the window's own table, so these are asked first.
      for (const ui::Accelerator& key :
           {ui::Accelerator(ui::VKEY_E, ui::EF_CONTROL_DOWN),
            ui::Accelerator(ui::VKEY_F2, ui::EF_NONE)}) {
        focus->RegisterAccelerator(
            key, ui::AcceleratorManager::kNormalPriority, this);
      }
    }
  }
  Palette(const Palette&) = delete;
  Palette& operator=(const Palette&) = delete;
  ~Palette() override {
    Hide();
    contents_.reset();
    if (host_) {
      if (views::FocusManager* focus = host_->GetFocusManager()) {
        focus->UnregisterAccelerators(this);
      }
    }
  }

  bool showing() const { return !!widget_; }
  void set_did_close(base::CallbackListSubscription did_close) {
    did_close_ = std::move(did_close);
  }
  content::WebContents* contents() { return contents_.get(); }

  void Show() {
    if (!host_ || widget_) {
      if (widget_) {
        widget_->Activate();
      }
      return;
    }
    // A window that is not on screen (another workspace's, put away) has no
    // place for the box, and a box shown from it would take the screen from
    // the window that is.
    if (!host_->IsVisible() || host_->IsMinimized()) {
      return;
    }
    let_go_.Stop();
    const bool loaded = !!contents_;
    if (!contents_) {
      content::WebContents::CreateParams create(browser_->GetProfile());
      contents_ = content::WebContents::Create(create);
      contents_->SetDelegate(this);
      // The box's own colour until the page has drawn: no flash of white.
      contents_->SetPageBaseBackgroundColor(BoxColor());
      contents_->GetController().LoadURL(GURL(kPaletteUrl), content::Referrer(),
                                         ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                                         std::string());
    }

    // A popup, not a bubble: a bubble has a frame of its own and takes no
    // contents view (Widget::SetContentsView checks).
    views::Widget::InitParams params(
        views::Widget::InitParams::CLIENT_OWNS_WIDGET,
        views::Widget::InitParams::TYPE_POPUP);
    params.name = "CommandPalette";
    params.parent = host_->GetNativeView();
    params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
    params.activatable = views::Widget::InitParams::Activatable::kYes;
    params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
    params.bounds = Place();
    widget_ = std::make_unique<views::Widget>();
    widget_->Init(std::move(params));
    auto panel = std::make_unique<Panel>(browser_->GetProfile());
    panel->web_view()->SetWebContents(contents_.get());
    web_view_ = panel->web_view();
    widget_->SetContentsView(std::move(panel));
    widget_observation_.Observe(widget_.get());

    // Only the compositor moves anything: the window fades in as one layer.
    ui::Layer* layer = widget_->GetLayer();
    const bool animate = layer && gfx::Animation::ShouldRenderRichAnimation();
    if (animate) {
      layer->SetOpacity(0.0f);
    }
    widget_->Show();
    web_view_->RequestFocus();
    contents_->Focus();
    if (animate) {
      ui::ScopedLayerAnimationSettings fade(layer->GetAnimator());
      fade.SetTransitionDuration(kFadeIn);
      fade.SetTweenType(gfx::Tween::EASE_OUT);
      layer->SetOpacity(1.0f);
    }
    if (loaded) {
      // The page is as it was left. Being shown again is its cue to start
      // over with the tabs as they are now (it listens for the change).
      contents_->WasShown();
    }
  }

  void Hide() {
    if (!widget_) {
      return;
    }
    widget_observation_.Reset();
    if (web_view_) {
      web_view_->SetWebContents(nullptr);
      web_view_ = nullptr;
    }
    widget_->CloseNow();
    widget_.reset();
    if (contents_) {
      contents_->WasHidden();
      let_go_.Start(FROM_HERE, kKeepLoaded,
                    base::BindOnce(&Palette::LetGo, base::Unretained(this)));
    }
  }

  // ui::AcceleratorTarget:
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    if (widget_) {
      Hide();
    } else {
      Show();
    }
    return true;
  }
  bool CanHandleAccelerators() const override { return true; }

  // views::WidgetObserver:
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override {
    // Clicking anywhere else puts it away. Not from inside the notification:
    // the window is still being told.
    if (widget == widget_.get() && !active) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(&Palette::Hide, weak_factory_.GetWeakPtr()));
    }
  }
  void OnWidgetBoundsChanged(views::Widget* widget,
                             const gfx::Rect& bounds) override {
    if (widget == host_ && widget_) {
      widget_->SetBounds(Place());
    }
  }
  void OnWidgetDestroying(views::Widget* widget) override {
    if (widget == host_) {
      Hide();
      if (views::FocusManager* focus = host_->GetFocusManager()) {
        focus->UnregisterAccelerators(this);
      }
      host_observation_.Reset();
      host_ = nullptr;
    }
  }

  // content::WebContentsDelegate:
  bool HandleContextMenu(content::RenderFrameHost& render_frame_host,
                         const content::ContextMenuParams& params) override {
    return true;  // none: it is a box to type in, not a page
  }

 private:
  // Centred over the window, a little under its top; never wider than it.
  gfx::Rect Place() const {
    const gfx::Rect window = host_->GetClientAreaBoundsInScreen();
    const int width =
        std::max(320, std::min(kWidth, window.width() - 2 * kSideGap));
    const int height =
        std::max(240, std::min(kHeight, window.height() - kFromTop - kSideGap));
    return gfx::Rect(window.x() + (window.width() - width) / 2 - kShadow,
                     window.y() + kFromTop - kShadow, width + 2 * kShadow,
                     height + 2 * kShadow);
  }

  void LetGo() {
    if (!widget_) {
      contents_.reset();
    }
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  raw_ptr<views::Widget> host_;
  std::unique_ptr<content::WebContents> contents_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::WebView> web_view_ = nullptr;
  base::OneShotTimer let_go_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      host_observation_{this};
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
  base::CallbackListSubscription did_close_;
  base::WeakPtrFactory<Palette> weak_factory_{this};
};

std::map<BrowserWindowInterface*, std::unique_ptr<Palette>>& All() {
  static base::NoDestructor<
      std::map<BrowserWindowInterface*, std::unique_ptr<Palette>>>
      all;
  return *all;
}

Palette* Find(BrowserWindowInterface* browser) {
  const auto it = All().find(browser);
  return it == All().end() ? nullptr : it->second.get();
}

}  // namespace

void AttachCommandPalette(BrowserWindowInterface* browser) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !browser->GetProfile() || All().contains(browser)) {
    return;
  }
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!browser_view || !browser_view->GetWidget()) {
    return;
  }
  auto palette = std::make_unique<Palette>(browser, browser_view->GetWidget());
  palette->set_did_close(browser->RegisterBrowserDidClose(base::BindRepeating(
      [](BrowserWindowInterface* browser) { All().erase(browser); })));
  All().emplace(browser, std::move(palette));
}

void ShowCommandPalette(BrowserWindowInterface* browser) {
  if (Palette* palette = Find(browser)) {
    palette->Show();
  }
}

void CloseCommandPalette(BrowserWindowInterface* browser) {
  if (Palette* palette = Find(browser)) {
    palette->Hide();
  }
}

bool CommandPaletteShowing(BrowserWindowInterface* browser) {
  Palette* palette = Find(browser);
  return palette && palette->showing();
}

BrowserWindowInterface* CommandPaletteWindowOf(content::WebContents* contents) {
  if (!contents) {
    return nullptr;
  }
  for (const auto& [browser, palette] : All()) {
    if (palette->contents() == contents) {
      return browser;
    }
  }
  return nullptr;
}

}  // namespace mast
