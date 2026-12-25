// Copyright 2026 The Mast Authors

#ifndef MAST_COMMON_MAST_DOWNLOAD_STATE_H_
#define MAST_COMMON_MAST_DOWNLOAD_STATE_H_

#include <stddef.h>
#include <stdint.h>

#include <string>

#include "base/time/time.h"

// The download settings Chromium's download code reads (it sits below
// //chrome and can't see prefs). Written on the UI thread by
// mast/browser/ui/mast_downloads.h, read on the download sequences.
namespace mast {

// How many connections one download may use. 1 is one stream, which is all
// Chromium does on a desktop; more split a large file into parts that are
// fetched side by side and written into the one part file. 0 until Mast has
// set it: Chromium's own answer applies then.
int DownloadConnections();
void SetDownloadConnections(int connections);

// The same for one download, which is what counts when two come from one
// site: a browser gets six connections to a site over HTTP/1.1 and no more,
// so a second download from a site that already has one in parts would find
// none left and sit there, not even on the list, until the first ends. The
// browser side answers (mast/browser/ui/mast_downloads.cc); 0 is "no answer",
// and DownloadConnections() applies. UI thread only, where Chromium asks.
using DownloadConnectionsForFn = int (*)(const std::string& guid,
                                         const std::string& host);
void SetDownloadConnectionsFor(DownloadConnectionsForFn answer);
int DownloadConnectionsFor(const std::string& guid, const std::string& host);

// The speed limit for all downloads together, in bytes a second; 0 is none.
int64_t DownloadSpeedLimit();
void SetDownloadSpeedLimit(int64_t bytes_per_second);

// Called after `bytes` more were read from the network: how long that reader
// waits before it reads again, so that every download together stays at the
// limit. Zero without a limit.
base::TimeDelta DownloadSpeedWait(size_t bytes);

// What a download that stops (a lost connection, a server error) hands to
// BaseFile::Finish as the size it expects. Chromium 159 hands over the length
// it thinks the file will have, and without one falls back to the number of
// bytes received; for a file fetched in parts that still has holes that is a
// count, not where the file ends, so the file is cut short there and what the
// later parts had fetched is gone while the list still says it is there. The
// next try then leaves zeros where that data was. With this the stop path
// neither cuts nor re-reads a file that isn't whole yet: it is only closed.
inline constexpr int64_t kPartFileStaysAsItIs = 0;

// Whether a download that is running when the browser closes keeps its part
// file and goes on from there next time (mast/common/mast_download_exit.h).
bool KeepDownloadsAtExit();
void SetKeepDownloadsAtExit(bool keep);

}  // namespace mast

#endif  // MAST_COMMON_MAST_DOWNLOAD_STATE_H_
