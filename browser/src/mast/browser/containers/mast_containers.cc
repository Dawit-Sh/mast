// Copyright 2026 The Mast Authors

#include "mast/browser/containers/mast_containers.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/supports_user_data.h"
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
#include "content/public/browser/security_principal.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/common/url_utils.h"
#include "services/network/public/mojom/clear_data_filter.mojom.h"
#include "services/network/public/mojom/network_context.mojom.h"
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

content::StoragePartitionConfig ConfigFor(content::BrowserContext* context,
                                          std::string_view id) {
  return content::StoragePartitionConfig::Create(
      context, DomainFor(id), /*partition_name=*/std::string(),
      /*in_memory=*/false);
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
  return container;
}

base::DictValue ToValue(const Container& container) {
  return base::DictValue()
      .Set("id", container.id)
      .Set("name", container.name)
      .Set("color", container.color);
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
                       int color) {
  Container container;
  if (!ContainersAvailable(context)) {
    return container;
  }
  PrefService* prefs = Prefs(context);
  container.id = NewId(GetContainers(context), prefs);
  container.name = std::string(name);
  container.color =
      std::clamp(color, 0, static_cast<int>(kContainerColors.size()) - 1);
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

  // The HTTP cache isn't part of what Obliterate clears in a loaded partition.
  if (content::StoragePartition* partition = context->GetStoragePartition(
          ConfigFor(context, id), /*can_create=*/false)) {
    partition->GetNetworkContext()->ClearHttpCache(
        base::Time(), base::Time::Max(), nullptr, base::DoNothing());
  }
  Obliterate(context, std::string(id));
}

void KeepContainerFolders(content::BrowserContext* context,
                          std::unordered_set<base::FilePath>* paths) {
  if (!paths || !ContainersAvailable(context)) {
    return;
  }
  for (const Container& container : GetContainers(context)) {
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
  if (!FindContainer(context, id)) {
    return nullptr;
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
      context, real, ConfigFor(context, id));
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
