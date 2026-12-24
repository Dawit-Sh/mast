// Copyright 2026 The Mast Authors

#include "mast/common/mast_sleep_state.h"

#include <atomic>

namespace mast {

namespace {

// Written on the UI thread and read where Chromium's policies run.
std::atomic<int> g_sleep_after_minutes{0};
std::atomic<bool> g_restored_tabs_wait{false};

}  // namespace

int SleepAfterMinutes() {
  return g_sleep_after_minutes.load(std::memory_order_relaxed);
}

void SetSleepAfterMinutes(int minutes) {
  g_sleep_after_minutes.store(minutes < 0 ? 0 : minutes,
                              std::memory_order_relaxed);
}

bool RestoredTabsWait() {
  return g_restored_tabs_wait.load(std::memory_order_relaxed);
}

void SetRestoredTabsWait(bool wait) {
  g_restored_tabs_wait.store(wait, std::memory_order_relaxed);
}

}  // namespace mast
