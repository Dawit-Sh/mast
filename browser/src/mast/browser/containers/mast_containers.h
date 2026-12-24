// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_CONTAINERS_MAST_CONTAINERS_H_
#define MAST_BROWSER_CONTAINERS_MAST_CONTAINERS_H_

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkColor.h"

class GURL;
class PrefRegistrySimple;

namespace content {
class BrowserContext;
class SiteInstance;
}  // namespace content

namespace sessions {
class SerializedNavigationEntry;
class SessionCommand;
}  // namespace sessions

// Tab containers: a tab in a container keeps its own cookies, logins, storage
// and cache, apart from every other container and from plain tabs, so one site
// can be signed in as two people in two tabs.
//
// Each container is a content::StoragePartition of the profile (the mechanism
// <webview> and isolated web apps use), and a container tab's SiteInstance has
// that partition fixed, so every navigation in the tab stays in it. Which
// container a tab is in is read from its SiteInstance: there is no second
// source of truth to fall out of step.
//
// What does not change with the container: Mast's blocks. They are checked on
// every navigation (mast_navigation_throttle.h), whatever the storage, so a
// blocked site is blocked in every container.
//
// This target depends on //content and //components only, so any Chromium
// target can call it.
namespace mast {

// The list: [{"id": "kqzmwrtb", "name": "Work", "color": 1}, ...], in the
// user's order. A temporary container also has "keeps": "tabs" or "quit".
inline constexpr char kContainersPref[] = "mast.containers";
// Ids of removed containers whose folders are still on disk. Their data is
// cleared at once; the folder itself can only go while its partition isn't
// loaded, so that happens at the next start (FinishRemovedContainers).
// (Not "mast.containers.removed": a name under a list's name can't be stored.)
inline constexpr char kContainersRemovedPref[] = "mast.containers_removed";
// The key of a tab's container in the session's and the closed tabs' extra
// data (SessionTab::extra_data).
inline constexpr char kContainerExtraDataKey[] = "mast_container";

// How long a container keeps what its tabs store: the user's choice, per
// container. A kept container stores on disk, like the profile itself. A
// temporary one stores in memory only, so nothing of it can outlive Mast
// (a quit, a crash, a power cut), and the first kind is also emptied a moment
// after its last tab closes.
enum class ContainerKeeps {
  kAlways,          // "keep": until the container is deleted
  kUntilTabsClose,  // "tabs": until its last tab closes
  kUntilQuit,       // "quit": until Mast closes
};
// The names in the list and on chrome://mast/spaces. An unknown name is "keep".
std::string_view ContainerKeepsName(ContainerKeeps keeps);
ContainerKeeps ContainerKeepsFromName(std::string_view name);

struct Container {
  std::string id;    // 8 letters a to z; never reused, never shown
  std::string name;  // UTF-8
  int color = 0;     // index into kContainerColors
  ContainerKeeps keeps = ContainerKeeps::kAlways;

  bool temporary() const { return keeps != ContainerKeeps::kAlways; }
};

// A container's mark. Soft tones that sit on near-black without glowing, like
// ember, and none of them near it: ember (mast_palette.h) only ever means
// blocked.
struct ContainerColor {
  const char* id;
  const char16_t* name;
  SkColor color;
};
inline constexpr std::array<ContainerColor, 8> kContainerColors = {{
    {"sky", u"Sky", SkColorSetRGB(0x8A, 0xB4, 0xF8)},
    {"teal", u"Teal", SkColorSetRGB(0x6F, 0xCB, 0xD0)},
    {"mint", u"Mint", SkColorSetRGB(0x7F, 0xD4, 0xA8)},
    {"lime", u"Lime", SkColorSetRGB(0xB8, 0xD9, 0x7A)},
    {"gold", u"Gold", SkColorSetRGB(0xE2, 0xC5, 0x6A)},
    {"rose", u"Rose", SkColorSetRGB(0xF0, 0xA0, 0xC8)},
    {"lilac", u"Lilac", SkColorSetRGB(0xB7, 0xA4, 0xF5)},
    {"stone", u"Stone", SkColorSetRGB(0xB5, 0xB5, 0xB5)},
}};
SkColor ContainerSkColor(int color);

void RegisterContainerPrefs(PrefRegistrySimple* registry);

// Containers are a normal profile's: a private window has none (its tabs
// already forget everything).
bool ContainersAvailable(content::BrowserContext* context);

std::vector<Container> GetContainers(content::BrowserContext* context);
std::optional<Container> FindContainer(content::BrowserContext* context,
                                       std::string_view id);
// A new one at the end of the list.
Container AddContainer(content::BrowserContext* context,
                       std::string_view name,
                       int color,
                       ContainerKeeps keeps = ContainerKeeps::kAlways);
// Returns false if there is no such container.
bool EditContainer(content::BrowserContext* context,
                   std::string_view id,
                   std::string_view name,
                   int color);
bool MoveContainer(content::BrowserContext* context,
                   std::string_view id,
                   size_t to);
// Changes how long container `id` keeps what it stores: the list only.
// Returns false if there is no such container or it is that kind already. A
// kept container and a temporary one store in different places, and a tab's
// storage is chosen when the tab is made, so the caller reopens its tabs and
// empties the old place (mast/browser/ui/mast_container_ui.h,
// SetContainerKeeps).
bool EditContainerKeeps(content::BrowserContext* context,
                        std::string_view id,
                        ContainerKeeps keeps);
// Erases what container `id` holds now in one of its two places, memory
// (`in_memory`) or disk: cookies, storage, the HTTP cache, saved HTTP
// sign-ins, open connections. The container itself stays.
void EmptyContainerStore(content::BrowserContext* context,
                         std::string_view id,
                         bool in_memory);
// The "until its tabs close" containers that have had a tab since they were
// last emptied. After a tab has closed, the caller empties those with no tab
// left: it knows the tab strips, this target doesn't.
std::vector<std::string> ContainersToEmpty(content::BrowserContext* context);
void EmptyContainer(content::BrowserContext* context, std::string_view id);

// --- What a container holds, and clearing a part of it ---------------------

// The sites container `id` holds cookies for. A sign-in is a cookie, so this
// is where the container is signed in (and where it only was greeted with a
// cookie: the two can't be told apart from outside). Registrable domains
// ("google.com" for accounts.google.com), each once, sorted. `callback` runs
// later, always; with nothing for a container that holds none or is gone.
using ContainerSitesCallback =
    base::OnceCallback<void(std::vector<std::string>)>;
void GetContainerSites(content::BrowserContext* context,
                       std::string_view id,
                       ContainerSitesCallback callback);

enum class ContainerData {
  kCookies,     // sign-ins
  kCache,       // copies of pages and pictures; nothing is lost with it
  kSiteData,    // what sites saved: local storage, databases, service workers
  kEverything,
};
// Erases one part of what container `id` holds: for one site (`site` as
// GetContainerSites gives it), or for every site if `site` is empty. The
// cache is one store, so it goes whole or not at all: with a `site`, kCache
// does nothing and kEverything leaves it. `done` runs when it is gone,
// always.
void ClearContainerData(content::BrowserContext* context,
                        std::string_view id,
                        ContainerData what,
                        std::string_view site,
                        base::OnceClosure done);
// Takes it off the list and deletes what it stored: cookies, storage and
// cache now, the folder at the next start. The caller closes its tabs first
// (mast/browser/ui/mast_container_ui.h), since an open tab would write again.
void RemoveContainer(content::BrowserContext* context, std::string_view id);
// Adds the folder of every listed container to `paths`, the folders Chromium's
// clean-up of unused storage partitions must keep (web_applications'
// GarbageCollectStoragePartitionsCommand, run at a start after an app with
// its own storage was removed). It deletes every partition folder that is
// neither on that list nor loaded, and a container with no open tab isn't
// loaded: without this it would take the container's sign-ins with it.
void KeepContainerFolders(content::BrowserContext* context,
                          std::unordered_set<base::FilePath>* paths);
// At startup, before any tab loads: deletes the folders of containers removed
// in an earlier run, and what a container that is temporary now still has on
// disk from when it was a kept one. Only the first call for a profile does
// anything.
void FinishRemovedContainers(content::BrowserContext* context);

// The container of a tab or a SiteInstance; empty for a plain tab.
std::string ContainerIdOf(content::SiteInstance* site_instance);
std::string ContainerIdOf(content::WebContents* web_contents);
// The container itself, if the tab is in one that still exists.
std::optional<Container> ContainerOf(content::WebContents* web_contents);

// A SiteInstance for a new tab in container `id` that is about to load `url`.
// Null if there is no such container (the tab is then a plain one).
scoped_refptr<content::SiteInstance> ContainerSiteInstance(
    content::BrowserContext* context,
    const GURL& url,
    std::string_view id);

// "New tab in <container>": the id is set right before the tab is made and
// taken by KeepContainer in the same call stack. The caller takes it back
// after the call, in case no tab was made.
void SetContainerForNextTab(std::string_view id);
std::string TakeContainerForNextTab();

// A new tab is about to be made for `url` (browser_navigator.cc,
// CreateTargetContents). It goes in a container if "New tab in <container>"
// asked for one, or if the frame that opened it is in one: a link opened in
// a new tab stays in its container. A new tab nobody opened (the new tab
// button, Ctrl+T, a bookmark) is plain, whatever tab is in front. A window
// with an opener already shares its opener's SiteInstance, so it is left
// alone.
void KeepContainer(content::BrowserContext* context,
                   const GURL& url,
                   bool has_opener,
                   content::SiteInstance* source_site_instance,
                   content::WebContents* source_contents,
                   scoped_refptr<content::SiteInstance>* site_instance);
// A sleeping tab's replacement (tab_lifecycle_unit.cc) stays in `old`'s
// container.
void KeepContainerOnDiscard(content::WebContents* old,
                            content::WebContents::CreateParams* params);

// --- Sessions: a tab's container comes back with the tab -------------------

// The command that records `tab`'s container in the session file; null for a
// plain tab. (SessionServiceBase, when a tab is added and when the file is
// rewritten.)
std::unique_ptr<sessions::SessionCommand> ContainerSessionCommand(
    content::WebContents* tab);
// The same for a closed tab (BrowserLiveTabContext::GetExtraDataForTab), so
// "Reopen closed tab" reopens it in its container.
void AddContainerExtraData(content::WebContents* tab,
                           std::map<std::string, std::string>* extra_data);
// A tab being restored, from the session or from the closed tabs
// (browser_tabrestore.cc): if its extra data names a container that still
// exists, `params` gets that container's SiteInstance. The tab comes back on
// `navigations[selected_navigation]`.
void RestoreContainer(
    content::BrowserContext* context,
    base::span<const sessions::SerializedNavigationEntry> navigations,
    int selected_navigation,
    const std::map<std::string, std::string>& extra_data,
    content::WebContents::CreateParams* params);

}  // namespace mast

#endif  // MAST_BROWSER_CONTAINERS_MAST_CONTAINERS_H_
