// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_MAST_WALLPAPERS_H_
#define MAST_BROWSER_MAST_WALLPAPERS_H_

#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/callback.h"

class PrefService;
class Profile;

namespace mast {

// Customize's built-in pictures (design C26): public-domain paintings,
// shipped beside the browser in mast-wallpapers/ (wallpapers/CREDITS.md), each
// with a small copy for Customize (<id>.thumb.jpg). A new profile starts on
// the first one.
struct WallpaperPreset {
  const char* id;
  const char* name;  // short, for Customize
  const char* file;
  // What the new tab page writes in its corner: the painting, who painted it
  // and when.
  const char* title;
  const char* artist;
  const char* year;
  // One of the night paintings. They take turns (RotateWallpaperIfDue), in
  // the order they stand here.
  bool night;
};

inline constexpr WallpaperPreset kWallpaperPresets[] = {
    {"clyde", "Shipping on the Clyde", "clyde.jpg", "Shipping on the Clyde",
     "John Atkinson Grimshaw", "1881", true},
    {"greenwich-village", "Greenwich Village", "greenwich-village.jpg",
     "The City from Greenwich Village", "John Sloan", "1922", true},
    {"rhone", "Starry Night, Rhône", "rhone.jpg",
     "Starry Night Over the Rhône", "Vincent van Gogh", "1888", true},
    {"mcsorleys", "McSorley's Bar", "mcsorleys.jpg", "McSorley's Bar",
     "John Sloan", "1912", true},
    {"montmartre", "Boulevard Montmartre", "montmartre.jpg",
     "The Boulevard Montmartre at Night", "Camille Pissarro", "1897", true},
    {"chelsea", "Nocturne, Chelsea", "chelsea.jpg",
     "Nocturne: Blue and Silver, Chelsea", "James McNeill Whistler", "1871",
     true},
    {"night-cafe", "The Night Café", "night-cafe.jpg", "The Night Café",
     "Vincent van Gogh", "1888", true},
    {"thames", "Reflections on the Thames", "thames.jpg",
     "Reflections on the Thames, Westminster", "John Atkinson Grimshaw",
     "1880", true},
    {"port-of-london", "Port of London", "port-of-london.jpg",
     "Port of London, Night", "Maximilien Luce", "1894", true},
    {"folies-bergere", "Folies-Bergère", "folies-bergere.jpg",
     "A Bar at the Folies-Bergère", "Édouard Manet", "1882", true},
    {"lone-tenement", "The Lone Tenement", "lone-tenement.jpg",
     "The Lone Tenement", "George Bellows", "1909", true},
    {"moulin-rouge", "At the Moulin Rouge", "moulin-rouge.jpg",
     "At the Moulin Rouge", "Henri de Toulouse-Lautrec", "1892/95", true},
    {"sierra-nevada", "Sierra Nevada", "sierra-nevada.jpg",
     "Among the Sierra Nevada, California", "Albert Bierstadt", "1868", false},
    {"ulysses", "Ulysses", "ulysses.jpg", "Ulysses Deriding Polyphemus",
     "J. M. W. Turner", "1829", false},
    {"ninth-wave", "The Ninth Wave", "ninth-wave.jpg", "The Ninth Wave",
     "Ivan Aivazovsky", "1850", false},
};
inline constexpr char kDefaultWallpaperPreset[] = "clyde";

// Null for an unknown id.
const WallpaperPreset* FindWallpaperPreset(std::string_view id);

// "The Ninth Wave · Ivan Aivazovsky, 1850": one line, for Customize and the
// welcome page.
std::string WallpaperCredit(const WallpaperPreset& preset);

// The preset's file beside the browser, and its small copy.
base::FilePath WallpaperPresetPath(const WallpaperPreset& preset);
base::FilePath WallpaperPresetThumbPath(const WallpaperPreset& preset);

// Makes the preset the profile's picture: the file is copied to the profile's
// wallpaper (off the UI thread), the picture gets a new version, its tone is
// dark, and kWallpaperPresetPref remembers which one. Everything that shows
// the picture (the new tab page, the tab row, the blocked page) follows.
// `done(ok)` runs on the UI thread.
void UseWallpaperPreset(Profile* profile,
                        std::string_view id,
                        base::OnceCallback<void(bool)> done);

// The night paintings take turns: every few days (kWallpaperRotateDaysPref)
// the next one becomes the picture. Only while the setting is on and the
// picture is one of them; a picture of the user's own, one of the other
// built-in ones, or none, stays.

// Whether they are taking turns now, and every how many days (1 to 30).
bool WallpaperRotates(const PrefService* prefs);
int WallpaperRotationDays(const PrefService* prefs);

// Turns it on, every `days` days counted from now (the picture becomes the
// first night painting if it is not one of them), or off with 0. `done` runs
// on the UI thread, after the picture changed if it had to.
void SetWallpaperRotation(Profile* profile, int days, base::OnceClosure done);

// Moves on to the next night painting if the current one has had its days.
// Asked when a window opens and before a new tab page is made, so the change
// comes in with a new page and never under the reader. `done` runs on the UI
// thread either way, after the change if there is one.
void RotateWallpaperIfDue(Profile* profile, base::OnceClosure done);

}  // namespace mast

#endif  // MAST_BROWSER_MAST_WALLPAPERS_H_
