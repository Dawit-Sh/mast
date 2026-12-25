// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_DOWNLOADS_H_
#define MAST_BROWSER_UI_MAST_DOWNLOADS_H_

#include "base/files/file_path.h"
#include "base/time/time.h"

class Profile;

namespace download {
class DownloadItem;
}  // namespace download

// Downloads that look after themselves.
//
// Chromium fetches a file over one connection, stops for good when the
// connection drops (until someone clicks Resume), and throws away what it had
// when the browser closes. For a large file on a slow or unsteady line that
// means starting again and again. Mast changes four things, with the download
// code Chromium already has:
//
//  - A large file comes down over several connections at once, each writing
//    its own part of the one part file (Chromium's parallel downloading,
//    which it ships switched off on desktops and with three connections).
//  - A download that stops because the connection, the server or the browser
//    went away goes on by itself from where it was: after a few seconds, then
//    at longer waits, and at once when the network comes back. It only gives
//    up after several tries in a row that brought nothing.
//  - Closing the browser keeps the part file (mast_download_exit.h); the
//    download goes on the next time Mast opens.
//  - Only so many run at once; the rest wait their turn. And all of them
//    together can be held to a speed, so the line stays usable.
//
// A file only comes down in parts, and only picks up where it stopped, when
// its server allows it (it answers range requests and says which version of
// the file it has). Otherwise it comes down in one stream, and starts again
// from the beginning after a stop. That is the server's choice.
//
// The page is chrome://mast/downloads (mast/browser/webui/
// mast_downloads_handler.h).
namespace mast {

// Once for each profile, when a window of it is ready: publishes the settings
// (mast/common/mast_download_state.h) and starts looking after the profile's
// downloads. Calling it again is free.
void StartDownloads(Profile* profile);

// The settings, for every profile (local state).
// Connections for one download: 1 to 8.
int DownloadConnectionsSetting();
void SetDownloadConnectionsSetting(int connections);
// Downloads running at once; 0 for no limit.
int MaxActiveDownloads();
void SetMaxActiveDownloads(int downloads);
// All downloads together, in KB a second; 0 for no limit.
int DownloadSpeedLimitKb();
void SetDownloadSpeedLimitKb(int kb_per_second);
bool KeepDownloadsAtExitSetting();
void SetKeepDownloadsAtExitSetting(bool keep);
bool AutoResumeDownloads();
void SetAutoResumeDownloads(bool resume);

// What Mast is doing with a download, beyond the state Chromium gives it.
enum class DownloadCare {
  kNone,
  // Waiting for one of the places (MaxActiveDownloads) to come free.
  kQueued,
  // Stopped, and Mast will try again by itself.
  kRetrying,
};
struct DownloadNote {
  DownloadCare care = DownloadCare::kNone;
  // For kRetrying: how long until the next try (zero or less: any moment),
  // and whether the computer says it has no network just now.
  base::TimeDelta wait;
  bool offline = false;
};
DownloadNote NoteFor(Profile* profile, download::DownloadItem* item);

// The user's own pause and resume (from Mast's page). A paused download
// leaves the queue; a resumed one starts now, whatever the queue says.
void PauseDownloadByUser(Profile* profile, download::DownloadItem* item);
void ResumeDownloadByUser(Profile* profile, download::DownloadItem* item);

// True for a download the user sees as one: not a page being saved, not what
// an extension or the browser fetched for itself.
bool IsUserDownload(download::DownloadItem* item);

// Where the profile's downloads go, and that folder opened in the file
// manager.
base::FilePath DownloadsFolder(Profile* profile);
void OpenDownloadsFolder(Profile* profile);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_DOWNLOADS_H_
