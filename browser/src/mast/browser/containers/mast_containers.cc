// Copyright 2026 The Mast Authors

#include "mast/browser/containers/mast_containers.h"

#include <algorithm>
#include <memory>
#include <set>
#include <utility>

#include "base/barrier_closure.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/serialized_navigation_entry.h"
#include "components/sessions/core/session_command.h"
#include "components/sessions/core/session_service_commands.h"
#include "components/user_prefs/user_prefs.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/browser_url_handler.h"
#include "content/public/browser/browsing_data_filter_builder.h"
#include "content/public/browser/security_principal.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/common/url_utils.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "net/cookies/canonical_cookie.h"
#include "services/network/public/mojom/clear_data_filter.mojom.h"
#include "services/network/public/mojom/cookie_manager.mojom.h"
#include "services/network/public/mojom/network_context.mojom.h"
#include "third_party/blink/public/common/storage_key/storage_key.h"
#include "url/gurl.h"

namespace mast {

namespace {

// A container's partition domain is this plus its id, with an empty partition
// name. One domain per container, because the content API that deletes a
// partition's folder works on a whole domain
// (BrowserContext::AsyncObliterateStoragePartition). Lower-case letters only,
// as StoragePartitionConfig asks of a domain.
constexpr std::string_view kDomainPrefix = "mastcontainer";
constexpr size_t kIdLength = 8;

bool IsContainerId(std::string_view id) {
  return id.size() == kIdLength &&
         std::ranges::all_of(id, [](char c) { return c >= 'a' && c <= 'z'; });
}

std::string DomainFor(std::string_view id) {
  return std::string(kDomainPrefix) + std::string(id);
}

// A kept container's partition is on disk. A temporary one's is in memory:
// nothing of it is ever written, so nothing can outlive Mast. The two are
// different partitions of the same domain, and a container uses one of them
// at a time (ContainerSiteInstance picks by the container's kind).
content::StoragePartitionConfig ConfigFor(content::BrowserContext* context,
                                          std::string_view id,
                                          bool in_memory) {
  return content::StoragePartitionConfig::Create(
      context, DomainFor(id), /*partition_name=*/std::string(), in_memory);
}

PrefService* Prefs(content::BrowserContext* context) {
  return context ? user_prefs::UserPrefs::Get(context) : nullptr;
}

std::optional<Container> FromValue(const base::Value& value) {
  const base::DictValue* dict = value.GetIfDict();
  if (!dict) {
    return std::nullopt;
  }
  const std::string* id = dict->FindString("id");
  const std::string* name = dict->FindString("name");
  if (!id || !name || !IsContainerId(*id)) {
    return std::nullopt;
  }
  Container container;
  container.id = *id;
  container.name = *name;
  container.color = std::clamp(dict->FindInt("color").value_or(0), 0,
                               static_cast<int>(kContainerColors.size()) - 1);
  if (const std::string* keeps = dict->FindString("keeps")) {
    container.keeps = ContainerKeepsFromName(*keeps);
  }
  return container;
}

base::DictValue ToValue(const Container& container) {
  base::DictValue value = base::DictValue()
                              .Set("id", container.id)
                              .Set("name", container.name)
                              .Set("color", container.color);
  if (container.temporary()) {
    value.Set("keeps", std::string(ContainerKeepsName(container.keeps)));
  }
  return value;
}

std::string NewId(const std::vector<Container>& taken, PrefService* prefs) {
  for (;;) {
    std::string id;
    for (size_t i = 0; i < kIdLength; ++i) {
      id.push_back(static_cast<char>('a' + base::RandIntInclusive(0, 25)));
    }
    const bool in_use = std::ranges::any_of(
        taken, [&](const Container& c) { return c.id == id; });
    // A removed container's folder may still be there: never hand its id out
    // again, or the new container would open on the old one's leftovers.
    const bool removed = std::ranges::any_of(
        prefs->GetList(kContainersRemovedPref),
        [&](const base::Value& v) { return v.is_string() && v.GetString() == id; });
    if (!in_use && !removed) {
      return id;
    }
  }
}

std::string& NextTabContainer() {
  static base::NoDestructor<std::string> id;
  return *id;
}

// Clears what a loaded partition holds and deletes the folder of one that
// isn't loaded. A loaded partition's folder stays until the next start.
void Obliterate(content::BrowserContext* context,
                const std::string& id,
                base::OnceClosure done = base::DoNothing()) {
  context->AsyncObliterateStoragePartition(DomainFor(id), base::DoNothing(),
                                           std::move(done));
}

// Erases everything a loaded partition holds. ClearData leaves the network
// layer's own caches alone: those are asked one by one.
void ClearPartition(content::StoragePartition* partition) {
  // All except the shader cache, as AsyncObliterateStoragePartition does.
  partition->ClearData(
      content::StoragePartition::REMOVE_DATA_MASK_ALL &
          ~static_cast<uint32_t>(
              content::StoragePartition::REMOVE_DATA_MASK_SHADER_CACHE),
      blink::StorageKey(), base::Time(), base::Time::Max(), base::DoNothing());
  network::mojom::NetworkContext* network = partition->GetNetworkContext();
  network->ClearHttpCache(base::Time(), base::Time::Max(), nullptr,
                          base::DoNothing());
  network->ClearHttpAuthCache(base::Time(), base::Time::Max(), nullptr,
                              base::DoNothing());
  network->CloseAllConnections(base::DoNothing());
}

// What ClearData is asked for, apart from cookies: what sites saved. Not the
// shader cache, as in ClearPartition.
constexpr uint32_t kSiteDataMask =
    content::StoragePartition::REMOVE_DATA_MASK_ALL &
    ~static_cast<uint32_t>(content::StoragePartition::REMOVE_DATA_MASK_COOKIES) &
    ~static_cast<uint32_t>(
        content::StoragePartition::REMOVE_DATA_MASK_SHADER_CACHE);

// The store container `id` uses now. A kept one is loaded if need be (its
// cookies are in its folder). A temporary one that isn't loaded holds nothing.
content::StoragePartition* StoreOf(content::BrowserContext* context,
                                   std::string_view id) {
  const std::optional<Container> container = FindContainer(context, id);
  if (!container) {
    return nullptr;
  }
  return context->GetStoragePartition(
      ConfigFor(context, id, container->temporary()),
      /*can_create=*/!container->temporary());
}

// A cookie's site: "google.com" for ".accounts.google.com". A host with no
// registrable domain (an address, localhost) is its own site.
std::string SiteOf(const net::CanonicalCookie& cookie) {
  const std::string host = cookie.DomainWithoutDot();
  const std::string site =
      net::registry_controlled_domains::GetDomainAndRegistry(
          host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  return site.empty() ? host : site;
}

void ListSites(ContainerSitesCallback callback,
               const std::vector<net::CanonicalCookie>& cookies) {
  std::set<std::string> sites;
  for (const net::CanonicalCookie& cookie : cookies) {
    std::string site = SiteOf(cookie);
    if (!site.empty()) {
      sites.insert(std::move(site));
    }
  }
  std::move(callback).Run(
      std::vector<std::string>(sites.begin(), sites.end()));
}

// The "until its tabs close" containers that got a tab since they were last
// emptied (ContainersToEmpty), kept with the profile.
struct UsedContainers : public base::SupportsUserData::Data {
  std::set<std::string> ids;
};
const void* const kUsedKey = &kUsedKey;

std::set<std::string>& Used(content::BrowserContext* context) {
  auto* used = static_cast<UsedContainers*>(context->GetUserData(kUsedKey));
  if (!used) {
    auto made = std::make_unique<UsedContainers>();
    used = made.get();
    context->SetUserData(kUsedKey, std::move(made));
  }
  return used->ids;
}

// Set on a profile once FinishRemovedContainers has run for it.
const void* const kRemovedFinishedKey = &kRemovedFinishedKey;

// A removed container's folder is gone: its id leaves the list.
void ForgetRemoved(base::WeakPtr<content::BrowserContext> context,
                   const std::string& id) {
  if (context) {
    ScopedListPrefUpdate(Prefs(context.get()), kContainersRemovedPref)
        ->EraseValue(base::Value(id));
  }
}

}  // namespace

SkColor ContainerSkColor(int color) {
  return kContainerColors[std::clamp(
                              color, 0,
                              static_cast<int>(kContainerColors.size()) - 1)]
      .color;
}

std::string_view ContainerKeepsName(ContainerKeeps keeps) {
  switch (keeps) {
    case ContainerKeeps::kUntilTabsClose:
      return "tabs";
    case ContainerKeeps::kUntilQuit:
      return "quit";
    case ContainerKeeps::kAlways:
      break;
  }
  return "keep";
}

ContainerKeeps ContainerKeepsFromName(std::string_view name) {
  if (name == "tabs") {
    return ContainerKeeps::kUntilTabsClose;
  }
  if (name == "quit") {
    return ContainerKeeps::kUntilQuit;
  }
  return ContainerKeeps::kAlways;
}

void RegisterContainerPrefs(PrefRegistrySimple* registry) {
  registry->RegisterListPref(kContainersPref);
  registry->RegisterListPref(kContainersRemovedPref);
}

bool ContainersAvailable(content::BrowserContext* context) {
  return context && !context->IsOffTheRecord() && Prefs(context) &&
         Prefs(context)->FindPreference(kContainersPref);
}

std::vector<Container> GetContainers(content::BrowserContext* context) {
  std::vector<Container> containers;
  if (!ContainersAvailable(context)) {
    return containers;
  }
  for (const base::Value& value : Prefs(context)->GetList(kContainersPref)) {
    if (std::optional<Container> container = FromValue(value)) {
      containers.push_back(std::move(*container));
    }
  }
  return containers;
}

std::optional<Container> FindContainer(content::BrowserContext* context,
                                       std::string_view id) {
  if (!IsContainerId(id)) {
    return std::nullopt;
  }
  for (Container& container : GetContainers(context)) {
    if (container.id == id) {
      return std::move(container);
    }
  }
  return std::nullopt;
}

Container AddContainer(content::BrowserContext* context,
                       std::string_view name,
                       int color,
                       ContainerKeeps keeps) {
  Container container;
  if (!ContainersAvailable(context)) {
    return container;
  }
  PrefService* prefs = Prefs(context);
  container.id = NewId(GetContainers(context), prefs);
  container.name = std::string(name);
  container.color =
      std::clamp(color, 0, static_cast<int>(kContainerColors.size()) - 1);
  container.keeps = keeps;
  ScopedListPrefUpdate(prefs, kContainersPref)->Append(ToValue(container));
  return container;
}

bool EditContainer(content::BrowserContext* context,
                   std::string_view id,
                   std::string_view name,
                   int color) {
  if (!ContainersAvailable(context)) {
    return false;
  }
  ScopedListPrefUpdate update(Prefs(context), kContainersPref);
  for (base::Value& value : update.Get()) {
    std::optional<Container> container = FromValue(value);
    if (container && container->id == id) {
      container->name = std::string(name);
      container->color =
          std::clamp(color, 0, static_cast<int>(kContainerColors.size()) - 1);
      value = base::Value(ToValue(*container));
      return true;
    }
  }
  return false;
}

bool MoveContainer(content::BrowserContext* context,
                   std::string_view id,
                   size_t to) {
  std::vector<Container> containers = GetContainers(context);
  const auto from = std::ranges::find_if(
      containers, [&](const Container& c) { return c.id == id; });
  if (from == containers.end()) {
    return false;
  }
  Container moved = std::move(*from);
  containers.erase(from);
  to = std::min(to, containers.size());
  containers.insert(containers.begin() + to, std::move(moved));
  base::ListValue list;
  for (const Container& container : containers) {
    list.Append(ToValue(container));
  }
  Prefs(context)->SetList(kContainersPref, std::move(list));
  return true;
}

bool EditContainerKeeps(content::BrowserContext* context,
                        std::string_view id,
                        ContainerKeeps keeps) {
  const std::optional<Container> now = FindContainer(context, id);
  if (!now || now->keeps == keeps) {
    return false;
  }
  ScopedListPrefUpdate update(Prefs(context), kContainersPref);
  for (base::Value& value : update.Get()) {
    std::optional<Container> container = FromValue(value);
    if (container && container->id == id) {
      container->keeps = keeps;
      value = base::Value(ToValue(*container));
      // Its open tabs were made under another kind: it is emptied when they
      // have closed all the same (or now, if it has none).
      if (keeps == ContainerKeeps::kUntilTabsClose) {
        Used(context).insert(container->id);
      }
      return true;
    }
  }
  return false;
}

void EmptyContainerStore(content::BrowserContext* context,
                         std::string_view id,
                         bool in_memory) {
  if (!context || !IsContainerId(id)) {
    return;
  }
  // Only if it is loaded: a store nothing has opened in this run has nothing
  // in memory, and its folder (a kept one's) is not this call's to delete.
  if (content::StoragePartition* partition = context->GetStoragePartition(
          ConfigFor(context, id, in_memory), /*can_create=*/false)) {
    ClearPartition(partition);
  }
}

std::vector<std::string> ContainersToEmpty(content::BrowserContext* context) {
  std::vector<std::string> ids;
  if (!ContainersAvailable(context)) {
    return ids;
  }
  std::set<std::string>& used = Used(context);
  for (auto it = used.begin(); it != used.end();) {
    const std::optional<Container> container = FindContainer(context, *it);
    if (!container || container->keeps != ContainerKeeps::kUntilTabsClose) {
      it = used.erase(it);  // deleted, or of another kind now
      continue;
    }
    ids.push_back(*it);
    ++it;
  }
  return ids;
}

void EmptyContainer(content::BrowserContext* context, std::string_view id) {
  if (!context) {
    return;
  }
  Used(context).erase(std::string(id));
  EmptyContainerStore(context, id, /*in_memory=*/true);
  EmptyContainerStore(context, id, /*in_memory=*/false);
}

void GetContainerSites(content::BrowserContext* context,
                       std::string_view id,
                       ContainerSitesCallback callback) {
  content::StoragePartition* store =
      ContainersAvailable(context) ? StoreOf(context, id) : nullptr;
  if (!store) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(std::move(callback), std::vector<std::string>()));
    return;
  }
  store->GetCookieManagerForBrowserProcess()->GetAllCookies(
      base::BindOnce(&ListSites, std::move(callback)));
}

void ClearContainerData(content::BrowserContext* context,
                        std::string_view id,
                        ContainerData what,
                        std::string_view site,
                        base::OnceClosure done) {
  content::StoragePartition* store =
      ContainersAvailable(context) ? StoreOf(context, id) : nullptr;
  const bool cookies =
      what == ContainerData::kCookies || what == ContainerData::kEverything;
  const bool site_data =
      what == ContainerData::kSiteData || what == ContainerData::kEverything;
  const bool cache = site.empty() && (what == ContainerData::kCache ||
                                      what == ContainerData::kEverything);
  const int parts = (cookies ? 1 : 0) + (site_data ? 1 : 0) + (cache ? 1 : 0);
  if (!store || parts == 0) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                             std::move(done));
    return;
  }
  const base::RepeatingClosure part_done =
      base::BarrierClosure(parts, std::move(done));
  if (cookies) {
    network::mojom::CookieDeletionFilterPtr filter =
        network::mojom::CookieDeletionFilter::New();
    if (!site.empty()) {
      filter->including_domains = std::vector<std::string>{std::string(site)};
    }
    store->GetCookieManagerForBrowserProcess()->DeleteCookies(
        std::move(filter),
        base::BindOnce([](base::OnceClosure then, uint32_t) {
          std::move(then).Run();
        }, part_done));
    if (site.empty()) {
      // Sign-ins the network layer holds besides cookies.
      store->GetNetworkContext()->ClearHttpAuthCache(
          base::Time(), base::Time::Max(), nullptr, base::DoNothing());
    }
  }
  if (site_data) {
    if (site.empty()) {
      store->ClearData(kSiteDataMask, blink::StorageKey(), base::Time(),
                       base::Time::Max(), part_done);
    } else {
      std::unique_ptr<content::BrowsingDataFilterBuilder> filter =
          content::BrowsingDataFilterBuilder::Create(
              content::BrowsingDataFilterBuilder::Mode::kDelete);
      filter->AddRegisterableDomain(std::string(site));
      store->ClearData(kSiteDataMask, filter.get(),
                       content::StoragePartition::StorageKeyPolicyMatcherFunction(),
                       /*cookie_deletion_filter=*/nullptr,
                       /*perform_storage_cleanup=*/false, base::Time(),
                       base::Time::Max(), part_done);
    }
  }
  if (cache) {
    store->GetNetworkContext()->ClearHttpCache(base::Time(), base::Time::Max(),
                                               nullptr, part_done);
    store->ClearCodeCaches(base::Time(), base::Time::Max(),
                           base::RepeatingCallback<bool(const GURL&)>(),
                           base::DoNothing());
  }
}

void RemoveContainer(content::BrowserContext* context, std::string_view id) {
  if (!ContainersAvailable(context) || !FindContainer(context, id)) {
    return;
  }
  PrefService* prefs = Prefs(context);
  {
    ScopedListPrefUpdate update(prefs, kContainersPref);
    update->EraseIf([&](const base::Value& value) {
      const std::optional<Container> container = FromValue(value);
      return container && container->id == id;
    });
  }
  ScopedListPrefUpdate(prefs, kContainersRemovedPref)->Append(std::string(id));

  // Both of its places, if loaded: Obliterate clears a loaded partition's
  // data but not the network layer's caches. Then the folder.
  EmptyContainer(context, id);
  Obliterate(context, std::string(id));
}

void KeepContainerFolders(content::BrowserContext* context,
                          std::unordered_set<base::FilePath>* paths) {
  if (!paths || !ContainersAvailable(context)) {
    return;
  }
  for (const Container& container : GetContainers(context)) {
    // A temporary container has no folder to keep.
    if (container.temporary()) {
      continue;
    }
    // Where Chromium keeps a partition domain's folder
    // (content/browser/storage_partition_impl_map.cc).
    paths->insert(context->GetPath()
                      .Append(FILE_PATH_LITERAL("Storage"))
                      .Append(FILE_PATH_LITERAL("ext"))
                      .AppendASCII(DomainFor(container.id)));
  }
}

void FinishRemovedContainers(content::BrowserContext* context) {
  if (!ContainersAvailable(context)) {
    return;
  }
  // Once per profile and run, for the first window. A container removed
  // later in this run has its partition loaded until Mast quits: asked again
  // for a second window, its folder would stay and its id would be forgotten.
  if (context->GetUserData(kRemovedFinishedKey)) {
    return;
  }
  context->SetUserData(kRemovedFinishedKey,
                       std::make_unique<base::SupportsUserData::Data>());
  const base::ListValue removed =
      Prefs(context)->GetList(kContainersRemovedPref).Clone();
  for (const base::Value& value : removed) {
    if (!value.is_string()) {
      continue;
    }
    const std::string& id = value.GetString();
    if (!IsContainerId(id) || FindContainer(context, id)) {
      ForgetRemoved(context->GetWeakPtr(), id);
      continue;
    }
    // No tab can be in a removed container (RestoreContainer only takes
    // listed ones), so its partition isn't loaded and the folder goes. That
    // runs at low priority, after the start: the id stays on the list until
    // it has, in case Mast quits first.
    Obliterate(context, id,
               base::BindOnce(&ForgetRemoved, context->GetWeakPtr(), id));
  }
  // A temporary container stores in memory. What it has on disk is from when
  // it was a kept one, and goes too: its tabs that come back use the memory
  // partition, so nothing has the folder open.
  for (const Container& container : GetContainers(context)) {
    if (container.temporary()) {
      Obliterate(context, container.id);
    }
  }
}

std::string ContainerIdOf(content::SiteInstance* site_instance) {
  if (!site_instance) {
    return std::string();
  }
  const std::string& domain = site_instance->GetSecurityPrincipal()
                                  .GetStoragePartitionConfig()
                                  .partition_domain();
  if (!domain.starts_with(kDomainPrefix)) {
    return std::string();
  }
  const std::string id = domain.substr(kDomainPrefix.size());
  return IsContainerId(id) ? id : std::string();
}

std::string ContainerIdOf(content::WebContents* web_contents) {
  return web_contents ? ContainerIdOf(web_contents->GetSiteInstance())
                      : std::string();
}

std::optional<Container> ContainerOf(content::WebContents* web_contents) {
  const std::string id = ContainerIdOf(web_contents);
  if (id.empty()) {
    return std::nullopt;
  }
  return FindContainer(web_contents->GetBrowserContext(), id);
}

scoped_refptr<content::SiteInstance> ContainerSiteInstance(
    content::BrowserContext* context,
    const GURL& url,
    std::string_view id) {
  const std::optional<Container> container = FindContainer(context, id);
  if (!container) {
    return nullptr;
  }
  if (container->keeps == ContainerKeeps::kUntilTabsClose) {
    Used(context).insert(container->id);
  }
  // The address that will really load (chrome://newtab becomes the new tab
  // page's own), as tab_util::GetSiteInstanceForNewTab does.
  GURL real = url;
  content::BrowserURLHandler::GetInstance()->RewriteURLIfNecessary(&real,
                                                                   context);
  // about:blank too: a SiteInstance of a fixed partition always gets a site
  // (the hook in content/browser/browsing_instance.cc), and the partition is
  // kept with the site.
  return content::SiteInstance::CreateForFixedStoragePartition(
      context, real, ConfigFor(context, id, container->temporary()));
}

void SetContainerForNextTab(std::string_view id) {
  NextTabContainer() = std::string(id);
}

std::string TakeContainerForNextTab() {
  return std::exchange(NextTabContainer(), std::string());
}

void KeepContainer(content::BrowserContext* context,
                   const GURL& url,
                   bool has_opener,
                   content::SiteInstance* source_site_instance,
                   content::WebContents* source_contents,
                   scoped_refptr<content::SiteInstance>* site_instance) {
  std::string id = TakeContainerForNextTab();
  if (has_opener) {
    return;
  }
  if (id.empty()) {
    id = ContainerIdOf(source_site_instance);
  }
  // Not `source_contents`: chrome::Navigate fills in the active tab when
  // nobody opened the new one (the new tab button, Ctrl+T, a bookmark), and a
  // new tab made that way is a plain one. A link has its frame's SiteInstance.
  if (id.empty()) {
    return;
  }
  if (scoped_refptr<content::SiteInstance> container =
          ContainerSiteInstance(context, url, id)) {
    *site_instance = std::move(container);
  }
}

void KeepContainerOnDiscard(content::WebContents* old,
                            content::WebContents::CreateParams* params) {
  const std::string id = ContainerIdOf(old);
  if (id.empty()) {
    return;
  }
  if (scoped_refptr<content::SiteInstance> container = ContainerSiteInstance(
          old->GetBrowserContext(), old->GetLastCommittedURL(), id)) {
    params->site_instance = std::move(container);
  }
}

std::unique_ptr<sessions::SessionCommand> ContainerSessionCommand(
    content::WebContents* tab) {
  const std::string id = ContainerIdOf(tab);
  if (id.empty()) {
    return nullptr;
  }
  return sessions::CreateAddTabExtraDataCommand(
      sessions::SessionTabHelper::IdForTab(tab), kContainerExtraDataKey, id);
}

void AddContainerExtraData(content::WebContents* tab,
                           std::map<std::string, std::string>* extra_data) {
  const std::string id = ContainerIdOf(tab);
  if (!id.empty()) {
    (*extra_data)[kContainerExtraDataKey] = id;
  }
}

void RestoreContainer(
    content::BrowserContext* context,
    base::span<const sessions::SerializedNavigationEntry> navigations,
    int selected_navigation,
    const std::map<std::string, std::string>& extra_data,
    content::WebContents::CreateParams* params) {
  const auto it = extra_data.find(kContainerExtraDataKey);
  if (it == extra_data.end() || selected_navigation < 0 ||
      static_cast<size_t>(selected_navigation) >= navigations.size()) {
    return;
  }
  const GURL& url = navigations[selected_navigation].virtual_url();
  // A tab that comes back on one of the browser's own pages (a new tab page it
  // never left) comes back plain: Chromium gives those their SiteInstance
  // when they load, not before.
  if (content::HasWebUIScheme(url)) {
    return;
  }
  if (scoped_refptr<content::SiteInstance> site_instance =
          ContainerSiteInstance(context, url, it->second)) {
    params->site_instance = std::move(site_instance);
  }
}

}  // namespace mast
