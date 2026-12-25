// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_window_drag.h"

#include "build/build_config.h"
#include "ui/views/widget/widget.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <cstdlib>

#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#endif

namespace mast {

#if BUILDFLAG(IS_WIN)
namespace {

// More than rounding adds is a real change of size (the window went to a
// screen with another scale): left alone.
constexpr int kRounding = 3;

// One tab drag at a time, on the UI thread.
struct Drag {
  // The window the drag began in, its pixels then, whether it was maximised,
  // and its size when it is not.
  HWND source = nullptr;
  RECT was = {};
  bool zoomed = false;
  SIZE normal = {};
  // The window Chromium is placing right now, and the size it is to have.
  HWND placing = nullptr;
  SIZE size = {};
};

Drag& State() {
  static Drag state;
  return state;
}

HWND HandleOf(views::Widget* widget) {
  aura::Window* window = widget ? widget->GetNativeWindow() : nullptr;
  return window && window->GetHost()
             ? window->GetHost()->GetAcceleratedWidget()
             : nullptr;
}

// Not maximised and not minimised: a window whose pixels are its own.
bool Plain(HWND window) {
  return window && ::IsWindow(window) && !::IsZoomed(window) &&
         !::IsIconic(window);
}

SIZE SizeOf(const RECT& rect) {
  return {rect.right - rect.left, rect.bottom - rect.top};
}

// The same size but for what rounding adds.
bool Near(const SIZE& one, const SIZE& other) {
  return other.cx > 0 && other.cy > 0 &&
         std::abs(one.cx - other.cx) <= kRounding &&
         std::abs(one.cy - other.cy) <= kRounding;
}

}  // namespace
#endif  // BUILDFLAG(IS_WIN)

void WindowDragBegins(views::Widget* source) {
#if BUILDFLAG(IS_WIN)
  Drag& state = State();
  state = Drag();
  const HWND handle = HandleOf(source);
  if (!handle || !::IsWindow(handle) || ::IsIconic(handle) ||
      !::GetWindowRect(handle, &state.was)) {
    return;
  }
  state.source = handle;
  state.zoomed = ::IsZoomed(handle);
  WINDOWPLACEMENT placement = {};
  placement.length = sizeof(placement);
  if (::GetWindowPlacement(handle, &placement)) {
    state.normal = SizeOf(placement.rcNormalPosition);
  }
#endif
}

void WindowDragPlaces(views::Widget* window, bool fresh) {
#if BUILDFLAG(IS_WIN)
  Drag& state = State();
  state.placing = nullptr;
  const HWND handle = HandleOf(window);
  RECT now = {};
  if (!Plain(handle) || !::GetWindowRect(handle, &now)) {
    return;
  }
  state.placing = handle;
  state.size = SizeOf(now);
  if (!fresh || !state.source) {
    return;
  }
  // A window made for a tab is the size of the window the tab came from,
  // which Chromium has rounded for the screen's scale: that size exactly.
  if (!state.zoomed && Near(state.size, SizeOf(state.was))) {
    state.size = SizeOf(state.was);
  } else if (Near(state.size, state.normal)) {
    state.size = state.normal;
  }
#endif
}

void WindowDragPlaced(views::Widget* window) {
#if BUILDFLAG(IS_WIN)
  Drag& state = State();
  const HWND handle = HandleOf(window);
  const bool mine = handle && handle == state.placing;
  state.placing = nullptr;
  RECT now = {};
  if (!mine || !Plain(handle) || !::GetWindowRect(handle, &now)) {
    return;
  }
  const SIZE size = SizeOf(now);
  if ((size.cx == state.size.cx && size.cy == state.size.cy) ||
      !Near(size, state.size)) {
    return;
  }
  ::SetWindowPos(handle, nullptr, 0, 0, state.size.cx, state.size.cy,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
#endif
}

void WindowDragEnded(bool called_off, views::Widget* holder) {
#if BUILDFLAG(IS_WIN)
  const Drag drag = State();
  State() = Drag();
  if (called_off) {
    // Chromium has put the tabs back by now, and maximised the window again
    // if it was: then its place is not ours to set.
    if (drag.zoomed || !Plain(drag.source) ||
        !::IsWindowVisible(drag.source)) {
      return;
    }
    RECT now = {};
    if (::GetWindowRect(drag.source, &now) && ::EqualRect(&now, &drag.was)) {
      return;
    }
    const SIZE size = SizeOf(drag.was);
    ::SetWindowPos(drag.source, nullptr, drag.was.left, drag.was.top, size.cx,
                   size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
    return;
  }
  // The tabs are in `holder` to stay. If it is hidden, Esc hid it (see the
  // header) and nothing would ever show it again.
  const HWND handle = HandleOf(holder);
  if (!handle || !::IsWindow(handle) || ::IsWindowVisible(handle)) {
    return;
  }
  // The window the drag began in has closed: this one stands in for it, so
  // Esc leaves a window with those tabs where there was one.
  const bool stands_in = drag.source && !::IsWindow(drag.source);
  if (stands_in && drag.zoomed) {
    holder->Maximize();
  } else if (stands_in && !::IsIconic(handle) && !::IsZoomed(handle)) {
    const SIZE size = SizeOf(drag.was);
    ::SetWindowPos(handle, nullptr, drag.was.left, drag.was.top, size.cx,
                   size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  if (!::IsWindowVisible(handle)) {
    holder->Show();
  }
#endif
}

}  // namespace mast
