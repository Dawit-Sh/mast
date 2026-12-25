// Copyright 2026 The Mast Authors

#include "mast/browser/mast_wallpapers.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/strcat.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/mast_theme.h"

namespace mast {

namespace {

// The night painting after `current`, in the list's order and around again;
// the first one when `current` is not one of them.
const WallpaperPreset* NextNightPreset(std::string_view current) {
  const WallpaperPreset* first = nullptr;
  bool take = false;
  for (const WallpaperPreset& preset : kWallpaperPresets) {
    if (!preset.night) {
      continue;
    }
    if (!first) {
      first = &preset;
    }
    if (take) {
      return &preset;
    }
    take = current == preset.id;
  }
  return first;
}

bool IsNightPreset(const PrefService* prefs) {
  if (prefs->GetInteger(kWallpaperPref) <= 0) {
    return false;
  }
  const WallpaperPreset* preset =
      FindWallpaperPreset(prefs->GetString(kWallpaperPresetPref));
  return preset && preset->night;
}

// A change of picture under way, by profile folder: whoever asks meanwhile
// (a window and its new tab page, at a start) waits for the same one.
std::map<base::FilePath, std::vector<base::OnceClosure>>& Changing() {
  static base::NoDestructor<
      std::map<base::FilePath, std::vector<base::OnceClosure>>>
      changing;
  return *changing;
}

void RunWaiting(const base::FilePath& profile_path, bool) {
  auto node = Changing().extract(profile_path);
  if (node.empty()) {
    return;
  }
  for (base::OnceClosure& done : node.mapped()) {
    std::move(done).Run();
  }
}

}  // namespace

const WallpaperPreset* FindWallpaperPreset(std::string_view id) {
  for (const WallpaperPreset& preset : kWallpaperPresets) {
    if (id == preset.id) {
      return &preset;
    }
  }
  return nullptr;
}

std::string WallpaperCredit(const WallpaperPreset& preset) {
  return base::StrCat(
      {preset.title, " · ", preset.artist, ", ", preset.year});
}

base::FilePath WallpaperPresetPath(const WallpaperPreset& preset) {
  base::FilePath dir;
  base::PathService::Get(base::DIR_ASSETS, &dir);
  return dir.AppendASCII("mast-wallpapers").AppendASCII(preset.file);
}

base::FilePath WallpaperPresetThumbPath(const WallpaperPreset& preset) {
  base::FilePath dir;
  base::PathService::Get(base::DIR_ASSETS, &dir);
  return dir.AppendASCII("mast-wallpapers")
      .AppendASCII(base::StrCat({preset.id, ".thumb.jpg"}));
}

void UseWallpaperPreset(Profile* profile,
                        std::string_view id,
                        base::OnceCallback<void(bool)> done) {
  const WallpaperPreset* preset = FindWallpaperPreset(id);
  if (!profile || !preset) {
    std::move(done).Run(false);
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&base::CopyFile, WallpaperPresetPath(*preset),
                     profile->GetPath().AppendASCII(kWallpaperFile)),
      base::BindOnce(
          [](base::WeakPtr<Profile> weak, std::string id,
             base::OnceCallback<void(bool)> done, bool copied) {
            Profile* profile = weak.get();
            if (!profile || !copied) {
              std::move(done).Run(false);
              return;
            }
            PrefService* prefs = profile->GetPrefs();
            // A new version per change, never reused (see kWallpaperPref).
            prefs->SetInteger(kWallpaperPref,
                              std::abs(prefs->GetInteger(kWallpaperPref)) + 1);
            prefs->SetString(kWallpaperTonePref, "dark");
            prefs->SetString(kWallpaperPresetPref, id);
            if (!ApplyTheme(prefs)) {
              RepaintBrowser();  // same colours, new picture
            }
            std::move(done).Run(true);
          },
          profile->GetWeakPtr(), std::string(id), std::move(done)));
}

bool WallpaperRotates(const PrefService* prefs) {
  return prefs->GetBoolean(kWallpaperRotatePref) && IsNightPreset(prefs);
}

int WallpaperRotationDays(const PrefService* prefs) {
  return std::clamp(prefs->GetInteger(kWallpaperRotateDaysPref), 1, 30);
}

void SetWallpaperRotation(Profile* profile, int days, base::OnceClosure done) {
  if (!profile || profile->IsOffTheRecord()) {
    std::move(done).Run();
    return;
  }
  PrefService* prefs = profile->GetPrefs();
  if (days <= 0) {
    prefs->SetBoolean(kWallpaperRotatePref, false);
    std::move(done).Run();
    return;
  }
  prefs->SetBoolean(kWallpaperRotatePref, true);
  prefs->SetInteger(kWallpaperRotateDaysPref, std::clamp(days, 1, 30));
  prefs->SetTime(kWallpaperRotatedAtPref, base::Time::Now());
  if (IsNightPreset(prefs)) {
    std::move(done).Run();
    return;
  }
  UseWallpaperPreset(
      profile, NextNightPreset(std::string_view())->id,
      base::BindOnce([](base::OnceClosure done, bool) { std::move(done).Run(); },
                     std::move(done)));
}

void RotateWallpaperIfDue(Profile* profile, base::OnceClosure done) {
  if (!profile || profile->IsOffTheRecord()) {
    std::move(done).Run();
    return;
  }
  auto changing = Changing().find(profile->GetPath());
  if (changing != Changing().end()) {
    changing->second.push_back(std::move(done));
    return;
  }
  PrefService* prefs = profile->GetPrefs();
  if (!WallpaperRotates(prefs)) {
    std::move(done).Run();
    return;
  }
  const base::Time now = base::Time::Now();
  const base::Time last = prefs->GetTime(kWallpaperRotatedAtPref);
  // No start yet, or a clock that was set back: the days count from now.
  if (last.is_null() || last > now) {
    prefs->SetTime(kWallpaperRotatedAtPref, now);
    std::move(done).Run();
    return;
  }
  if (now - last < base::Days(WallpaperRotationDays(prefs))) {
    std::move(done).Run();
    return;
  }
  // One step, however long the browser was away. Stamped before the copy, so
  // nothing asked meanwhile takes a second step.
  prefs->SetTime(kWallpaperRotatedAtPref, now);
  const base::FilePath path = profile->GetPath();
  Changing()[path].push_back(std::move(done));
  UseWallpaperPreset(
      profile, NextNightPreset(prefs->GetString(kWallpaperPresetPref))->id,
      base::BindOnce(&RunWaiting, path));
}

}  // namespace mast
