// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_builtin_extensions.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "base/base_paths.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/one_shot_event.h"
#include "base/path_service.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "chrome/browser/extensions/component_loader.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "extensions/browser/extension_file_task_runner.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_system.h"
#include "extensions/common/extension_id.h"
#include "extensions/common/extension_l10n_util.h"
#include "extensions/common/file_util.h"
#include "mast/browser/mast_prefs.h"

namespace mast {

namespace {

base::FilePath AdBlockerPath() {
  base::FilePath dir;
  base::PathService::Get(base::DIR_ASSETS, &dir);
  return dir.AppendASCII("mast-extensions").AppendASCII(kAdBlockerFolder);
}

// The profiles whose manifest is being read, by folder: a second window
// opening meanwhile does not start a second read.
std::set<base::FilePath>& Loading() {
  static base::NoDestructor<std::set<base::FilePath>> loading;
  return *loading;
}

// On the extensions' file sequence: the manifest, with the names it takes
// from _locales (__MSG_...__) filled in. Nothing when the folder is not there.
std::optional<base::DictValue> ReadManifest(const base::FilePath& dir) {
  std::string error;
  std::optional<base::DictValue> manifest =
      extensions::file_util::LoadManifest(dir, &error);
  if (!manifest) {
    return std::nullopt;  // a build made without it
  }
  if (!extension_l10n_util::LocalizeExtension(
          dir, &manifest.value(),
          extension_l10n_util::GzippedMessagesPermission::kDisallow, &error)) {
    LOG(ERROR) << "Built-in extension in " << dir.AsUTF8Unsafe() << ": "
               << error;
    return std::nullopt;
  }
  return manifest;
}

void Add(base::WeakPtr<Profile> weak,
         const base::FilePath& dir,
         std::optional<base::DictValue> manifest) {
  Profile* profile = weak.get();
  if (!profile) {
    return;
  }
  Loading().erase(profile->GetPath());
  if (!manifest || !profile->GetPrefs()->GetBoolean(kAdBlockerPref)) {
    return;
  }
  extensions::ComponentLoader* loader =
      extensions::ComponentLoader::Get(profile);
  if (!loader || loader->Exists(kAdBlockerId)) {
    return;
  }
  // Its button starts in the bar, where the per-site switch and the count of
  // what it blocked are. Once: taken off by hand, it stays off.
  if (!profile->GetPrefs()->GetBoolean(kAdBlockerPinnedPref)) {
    profile->GetPrefs()->SetBoolean(kAdBlockerPinnedPref, true);
    extensions::ExtensionPrefs* prefs = extensions::ExtensionPrefs::Get(profile);
    extensions::ExtensionIdList pinned = prefs->GetPinnedExtensions();
    const extensions::ExtensionId id(kAdBlockerId);
    if (std::find(pinned.begin(), pinned.end(), id) == pinned.end()) {
      pinned.push_back(id);
      prefs->SetPinnedExtensions(pinned);
    }
  }
  loader->Add(std::move(*manifest), dir);
}

void OnManifest(base::WeakPtr<Profile> weak,
                const base::FilePath& dir,
                std::optional<base::DictValue> manifest) {
  Profile* profile = weak.get();
  if (!profile) {
    return;
  }
  // Once the installed extensions are in: before that the loader only notes
  // an extension down, and by now it has gone through its notes.
  extensions::ExtensionSystem::Get(profile)->ready().Post(
      FROM_HERE, base::BindOnce(&Add, weak, dir, std::move(manifest)));
}

}  // namespace

void LoadBuiltInExtensions(Profile* profile) {
  if (!profile) {
    return;
  }
  profile = profile->GetOriginalProfile();
  if (profile->IsGuestSession() || profile->IsSystemProfile() ||
      !profile->GetPrefs()->GetBoolean(kAdBlockerPref)) {
    return;
  }
  extensions::ComponentLoader* loader =
      extensions::ComponentLoader::Get(profile);
  if (!loader || loader->Exists(kAdBlockerId) ||
      !Loading().insert(profile->GetPath()).second) {
    return;
  }
  const base::FilePath dir = AdBlockerPath();
  extensions::GetExtensionFileTaskRunner()->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadManifest, dir),
      base::BindOnce(&OnManifest, profile->GetWeakPtr(), dir));
}

void SetAdBlocker(Profile* profile, bool on) {
  if (!profile) {
    return;
  }
  profile = profile->GetOriginalProfile();
  profile->GetPrefs()->SetBoolean(kAdBlockerPref, on);
  if (on) {
    LoadBuiltInExtensions(profile);
    return;
  }
  extensions::ComponentLoader* loader =
      extensions::ComponentLoader::Get(profile);
  const extensions::ExtensionId id(kAdBlockerId);
  if (loader && loader->Exists(id)) {
    loader->Remove(id);
  }
}

}  // namespace mast
