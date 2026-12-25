// Copyright 2026 The Mast Authors

#ifndef MAST_COMMON_MAST_DOWNLOAD_EXIT_H_
#define MAST_COMMON_MAST_DOWNLOAD_EXIT_H_

#include "components/download/public/common/download_interrupt_reasons.h"
#include "components/download/public/common/download_item.h"
#include "mast/common/mast_download_state.h"

// Header only, and included only by the two places that end downloads as the
// browser closes (chrome's DownloadCoreServiceImpl and content's
// DownloadManagerImpl): both already build against the download item, and
// //mast/common itself stays on //base alone.
namespace mast {

// As the browser closes with `item` still running: Chromium cancels it and
// deletes what was downloaded. Mast stops it the way a lost connection would
// instead, with its part file kept and its progress written down, so it goes
// on from there the next time Mast opens (mast/browser/ui/mast_downloads.h
// resumes it).
//
// False when the item has to be cancelled as Chromium does: the setting is
// off, it belongs to a private window (whose list is gone with the window, so
// the part file would be left behind with nothing pointing at it), it has no
// file name yet, or it isn't a file download the user sees (a page being
// saved, something an extension or the browser fetched for itself).
inline bool KeepDownloadAtExit(download::DownloadItem* item,
                               bool off_the_record) {
  if (!KeepDownloadsAtExit() || off_the_record || !item ||
      item->GetTargetFilePath().empty() || item->IsTemporary() ||
      item->IsTransient() || item->IsSavePackageDownload()) {
    return false;
  }
  // The item's one public way to stop with its partial state kept. "Crash"
  // is the reason Chromium itself gives a download that was running when the
  // browser went away, and the one it lets the user pick up again.
  item->SimulateErrorForTesting(download::DOWNLOAD_INTERRUPT_REASON_CRASH);
  return item->GetState() == download::DownloadItem::INTERRUPTED;
}

}  // namespace mast

#endif  // MAST_COMMON_MAST_DOWNLOAD_EXIT_H_
