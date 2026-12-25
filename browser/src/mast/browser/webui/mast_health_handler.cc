// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_health_handler.h"

#include <string>

#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/path_service.h"
#include "base/task/thread_pool.h"
#include "base/version_info/version_info.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/chrome_paths.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/web_ui.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_connection_ring.h"
#include "mast/browser/ui/mast_health.h"
#include "mast/common/mast_product.h"

namespace mast {

namespace {

constexpr base::TaskTraits kFiles = {base::MayBlock(),
                                     base::TaskPriority::USER_VISIBLE};

PrefService* LocalState() {
  return g_browser_process ? g_browser_process->local_state() : nullptr;
}

// Where the crash files are: <User Data>/Crashpad/reports.
base::FilePath CrashFolder() {
  base::FilePath folder;
  if (!base::PathService::Get(chrome::DIR_CRASH_DUMPS, &folder)) {
    return base::FilePath();
  }
  return folder;
}

// How many crash files there are and how big they are together. With
// `remove`, they are deleted first.
std::pair<int, int64_t> CrashFiles(base::FilePath folder, bool remove) {
  int count = 0;
  int64_t bytes = 0;
  if (folder.empty()) {
    return {count, bytes};
  }
  base::FileEnumerator files(folder, /*recursive=*/true,
                             base::FileEnumerator::FILES,
                             FILE_PATH_LITERAL("*.dmp"));
  for (base::FilePath file = files.Next(); !file.empty();
       file = files.Next()) {
    if (remove && base::DeleteFile(file)) {
      continue;
    }
    ++count;
    bytes += files.GetInfo().GetSize();
  }
  return {count, bytes};
}

}  // namespace

MastHealthHandler::MastHealthHandler() = default;

MastHealthHandler::~MastHealthHandler() {
  MastConnection::Get().RemoveObserver(this);
}

void MastHealthHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastHealthHandler::RegisterMessages() {
  On("healthGet", &MastHealthHandler::HandleGet);
  On("healthClear", &MastHealthHandler::HandleClear);
  On("healthRing", &MastHealthHandler::HandleRing);
  On("healthPreview", &MastHealthHandler::HandlePreview);
  On("healthFolder", &MastHealthHandler::HandleFolder);
  On("healthDeleteFiles", &MastHealthHandler::HandleDeleteFiles);
}

void MastHealthHandler::OnJavascriptAllowed() {
  MastConnection::Get().AddObserver(this);
  if (PrefService* local = LocalState()) {
    local_prefs_.Init(local);
    for (const char* pref : {kHealthEventsPref, kConnectionRingPref}) {
      if (local->FindPreference(pref)) {
        local_prefs_.Add(pref, base::BindRepeating(&MastHealthHandler::Send,
                                                   base::Unretained(this)));
      }
    }
  }
}

void MastHealthHandler::OnJavascriptDisallowed() {
  MastConnection::Get().RemoveObserver(this);
  local_prefs_.RemoveAll();
  weak_factory_.InvalidateWeakPtrs();
}

void MastHealthHandler::OnConnectionChanged(bool online) {
  Send();
}

void MastHealthHandler::Send() {
  if (!IsJavascriptAllowed()) {
    return;
  }
  PrefService* local = LocalState();
  const HealthStart start = HealthOfThisStart();
  base::DictValue state;
  state.Set("name", kProductName);
  state.Set("version", std::string(version_info::GetVersionNumber()));
  state.Set("afterCrash", start.after_crash);
  state.Set("restored", start.restored);
  state.Set("inARow", start.in_a_row);
  state.Set("events", HealthEvents());
  state.Set("online", MastConnection::Get().online());
  state.Set("ring", !local || !local->FindPreference(kConnectionRingPref) ||
                        local->GetBoolean(kConnectionRingPref));
  state.Set("ringsShowing", ConnectionRingsShowing());
  state.Set("files", files_);
  state.Set("fileBytes", static_cast<double>(file_bytes_));
  CallJavascriptFunction("mastHealth", state);
}

void MastHealthHandler::Count() {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kFiles, base::BindOnce(&CrashFiles, CrashFolder(), false),
      base::BindOnce(&MastHealthHandler::OnCounted,
                     weak_factory_.GetWeakPtr()));
}

void MastHealthHandler::OnCounted(std::pair<int, int64_t> files) {
  files_ = files.first;
  file_bytes_ = files.second;
  Send();
}

void MastHealthHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  Send();
  Count();
}

void MastHealthHandler::HandleClear(const base::ListValue& args) {
  AllowJavascript();
  ClearHealthEvents();
  Send();
}

void MastHealthHandler::HandleRing(const base::ListValue& args) {
  AllowJavascript();
  PrefService* local = LocalState();
  if (local && local->FindPreference(kConnectionRingPref) && !args.empty() &&
      args[0].is_bool()) {
    local->SetBoolean(kConnectionRingPref, args[0].GetBool());
  }
  Send();
}

void MastHealthHandler::HandlePreview(const base::ListValue& args) {
  AllowJavascript();
  MastConnection::Get().Preview();
}

void MastHealthHandler::HandleFolder(const base::ListValue& args) {
  AllowJavascript();
  const base::FilePath folder = CrashFolder();
  if (!folder.empty()) {
    platform_util::OpenItem(Profile::FromWebUI(web_ui()), folder,
                            platform_util::OPEN_FOLDER,
                            platform_util::OpenOperationCallback());
  }
}

void MastHealthHandler::HandleDeleteFiles(const base::ListValue& args) {
  AllowJavascript();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, kFiles, base::BindOnce(&CrashFiles, CrashFolder(), true),
      base::BindOnce(&MastHealthHandler::OnCounted,
                     weak_factory_.GetWeakPtr()));
}

}  // namespace mast
