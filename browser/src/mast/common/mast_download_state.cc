// Copyright 2026 The Mast Authors

#include "mast/common/mast_download_state.h"

#include <algorithm>
#include <atomic>

#include "base/no_destructor.h"
#include "base/synchronization/lock.h"

namespace mast {

namespace {

// More than this many requests to one site are never sent at once over
// HTTP/1.1 (the socket pool allows six), so a higher number buys nothing.
constexpr int kMostConnections = 16;

std::atomic<int> g_connections{0};
std::atomic<int64_t> g_speed_limit{0};
std::atomic<bool> g_keep_at_exit{false};
std::atomic<DownloadConnectionsForFn> g_connections_for{nullptr};

}  // namespace

int DownloadConnections() {
  return g_connections.load(std::memory_order_relaxed);
}

void SetDownloadConnections(int connections) {
  g_connections.store(std::clamp(connections, 1, kMostConnections),
                      std::memory_order_relaxed);
}

void SetDownloadConnectionsFor(DownloadConnectionsForFn answer) {
  g_connections_for.store(answer, std::memory_order_relaxed);
}

int DownloadConnectionsFor(const std::string& guid, const std::string& host) {
  const DownloadConnectionsForFn answer =
      g_connections_for.load(std::memory_order_relaxed);
  return answer ? std::clamp(answer(guid, host), 0, kMostConnections) : 0;
}

int64_t DownloadSpeedLimit() {
  return g_speed_limit.load(std::memory_order_relaxed);
}

void SetDownloadSpeedLimit(int64_t bytes_per_second) {
  g_speed_limit.store(std::max<int64_t>(0, bytes_per_second),
                      std::memory_order_relaxed);
}

base::TimeDelta DownloadSpeedWait(size_t bytes) {
  const int64_t limit = DownloadSpeedLimit();
  if (limit <= 0) {
    return base::TimeDelta();
  }
  // One clock for every reader: the moment up to which the bytes read so far
  // are "paid for" at the limit. Each reader adds its bytes and waits until
  // then, so the readers share the limit however many there are.
  static base::NoDestructor<base::Lock> lock;
  static base::TimeTicks paid_until;
  base::AutoLock hold(*lock);
  const base::TimeTicks now = base::TimeTicks::Now();
  // A quiet spell is not saved up for a burst later.
  if (paid_until < now) {
    paid_until = now;
  }
  paid_until += base::Seconds(static_cast<double>(bytes) /
                              static_cast<double>(limit));
  return paid_until - now;
}

bool KeepDownloadsAtExit() {
  return g_keep_at_exit.load(std::memory_order_relaxed);
}

void SetKeepDownloadsAtExit(bool keep) {
  g_keep_at_exit.store(keep, std::memory_order_relaxed);
}

}  // namespace mast
