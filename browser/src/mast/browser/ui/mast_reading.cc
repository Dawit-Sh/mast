// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_reading.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/token.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/reading_list/reading_list_model_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/reading_list/core/reading_list_entry.h"
#include "components/reading_list/core/reading_list_model.h"
#include "components/reading_list/core/reading_list_model_observer.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/common/mhtml_generation_params.h"
#include "content/public/common/page_type.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/mast_blocks.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "net/base/filename_util.h"
#include "url/gurl.h"

namespace mast {

namespace {

constexpr base::FilePath::CharType kCopiesFolder[] =
    FILE_PATH_LITERAL("Deck Reading");

// A page that never finishes loading is copied as it stands after this long.
constexpr base::TimeDelta kLongestLoad = base::Seconds(40);

const void* const kReadingKey = &kReadingKey;

base::FilePath Folder(Profile* profile) {
  return profile->GetOriginalProfile()->GetPath().Append(kCopiesFolder);
}

// A copy's file name as made here: 32 hex digits and ".mhtml".
bool IsCopyName(const std::string& name) {
  constexpr std::string_view kEnd = ".mhtml";
  if (name.size() != 32 + kEnd.size() || !name.ends_with(kEnd)) {
    return false;
  }
  for (size_t i = 0; i < 32; ++i) {
    if (!base::IsHexDigit(name[i])) {
      return false;
    }
  }
  return true;
}

void DeleteLater(const base::FilePath& path) {
  base::ThreadPool::PostTask(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT},
      base::GetDeleteFileCallback(path));
}

ReadingListModel* ModelOf(Profile* profile) {
  return profile ? ReadingListModelFactory::GetForBrowserContext(profile)
                 : nullptr;
}

// Is this a page a copy may be taken of? (Loading or not.)
bool CanCopy(Profile* profile, content::WebContents* contents) {
  const GURL& url = contents->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS() || contents->WasDiscarded()) {
    return false;
  }
  // A blocked site shows the block page: nothing of the site to copy.
  if (MastBlocks::Get().IsBlocked(url) ||
      MastBlocks::Get().IsBlocked(contents->GetVisibleURL())) {
    return false;
  }
  content::NavigationEntry* entry =
      contents->GetController().GetLastCommittedEntry();
  if (!entry || entry->GetPageType() != content::PAGE_TYPE_NORMAL) {
    return false;
  }
  const std::optional<Container> container =
      FindContainer(profile, ContainerIdOf(contents));
  return !container || !container->temporary();
}

// A tab of the profile that shows `url`, or null.
content::WebContents* OpenTabShowing(Profile* profile, const GURL& url) {
  content::WebContents* found = nullptr;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* browser) {
        TabStripModel* model = browser->GetTabStripModel();
        for (int i = 0; model && i < model->count(); ++i) {
          content::WebContents* contents = model->GetWebContentsAt(i);
          if (contents->GetLastCommittedURL() == url ||
              contents->GetVisibleURL() == url) {
            found = contents;
            return false;
          }
        }
        return true;
      });
  return found;
}

void CloseTabOf(content::WebContents* contents) {
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  BrowserWindowInterface* browser =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
  if (!model) {
    return;
  }
  const int index = model->GetIndexOfTab(tab);
  // Not the window's only tab: a window can't be empty.
  if (index != TabStripModel::kNoTab && model->count() > 1) {
    model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
  }
}

// Records that `url`'s copy is `file`, if the entry is still on the list;
// the copy it had before goes. Otherwise the new file goes.
void CopyMade(base::WeakPtr<Profile> profile,
              const GURL& url,
              const std::string& file,
              int64_t size) {
  if (!profile) {
    return;
  }
  ReadingListModel* model = ModelOf(profile.get());
  const bool listed = model && model->loaded() && model->GetEntryByURL(url);
  if (size <= 0 || !listed) {
    DeleteLater(Folder(profile.get()).AppendASCII(file));
    return;
  }
  ScopedDictPrefUpdate update(profile->GetPrefs(), kReadingCopiesPref);
  if (const base::DictValue* old = update->FindDict(url.spec())) {
    const std::string* name = old->FindString("file");
    if (name && IsCopyName(*name) && *name != file) {
      DeleteLater(Folder(profile.get()).AppendASCII(*name));
    }
  }
  // A URL has dots in it: set by key, never by path.
  update->Set(url.spec(),
              base::DictValue()
                  .Set("file", file)
                  .Set("when", base::Time::Now().InMillisecondsFSinceUnixEpoch())
                  .Set("size", static_cast<double>(size)));
}

// Takes the copy of one tab's page once the tab has loaded, then goes away
// (with the tab, if it was opened for the copy).
class CopyWhenLoaded : public content::WebContentsObserver {
 public:
  static void Start(Profile* profile,
                    content::WebContents* contents,
                    const GURL& url,
                    bool close_after) {
    // Owns itself: gone with the tab or when the copy is done.
    new CopyWhenLoaded(profile, contents, url, close_after);
  }

 private:
  CopyWhenLoaded(Profile* profile,
                 content::WebContents* contents,
                 const GURL& url,
                 bool close_after)
      : content::WebContentsObserver(contents),
        profile_(profile->GetWeakPtr()),
        url_(url),
        close_after_(close_after) {
    // Never from here: Copy() may end with this object deleted. A page that
    // has loaded is copied at once, one that never finishes as it stands.
    timer_.Start(FROM_HERE,
                 contents->IsLoading() ? kLongestLoad : base::TimeDelta(),
                 base::BindOnce(&CopyWhenLoaded::Copy, base::Unretained(this)));
  }

  // content::WebContentsObserver:
  void DidStopLoading() override { Copy(); }
  void WebContentsDestroyed() override { delete this; }

  void Copy() {
    timer_.Stop();
    if (started_) {
      return;
    }
    started_ = true;
    if (!profile_ || !CanCopy(profile_.get(), web_contents())) {
      Finish();
      return;
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](const base::FilePath& folder) {
              return base::CreateDirectory(folder);
            },
            Folder(profile_.get())),
        base::BindOnce(&CopyWhenLoaded::FolderMade,
                       weak_factory_.GetWeakPtr()));
  }

  void FolderMade(bool made) {
    // The page may have gone elsewhere, or been blocked, meanwhile.
    if (!made || !profile_ || !CanCopy(profile_.get(), web_contents())) {
      Finish();
      return;
    }
    const std::string file =
        base::ToLowerASCII(base::Token::CreateRandom().ToString()) + ".mhtml";
    web_contents()->GenerateMHTML(
        content::MHTMLGenerationParams(
            Folder(profile_.get()).AppendASCII(file)),
        base::BindOnce(&CopyWhenLoaded::Generated, weak_factory_.GetWeakPtr(),
                       file));
  }

  void Generated(const std::string& file, int64_t size) {
    CopyMade(profile_, url_, file, size);
    Finish();
  }

  void Finish() {
    content::WebContents* contents = web_contents();
    const bool close = close_after_;
    // The tab closing destroys its contents, which deletes this: after the
    // next line `this` may be gone either way.
    delete this;
    if (close && contents) {
      CloseTabOf(contents);
    }
  }

  base::WeakPtr<Profile> profile_;
  const GURL url_;
  const bool close_after_;
  bool started_ = false;
  base::OneShotTimer timer_;
  base::WeakPtrFactory<CopyWhenLoaded> weak_factory_{this};
};

// One per profile: a page that joins the list gets its copy, an entry that
// leaves the list loses it.
//
// It lives on the profile, which outlives the reading list: the list goes
// with the profile's services, this with the profile itself. The list a
// profile hands out (DualReadingListModel) does not tell its observers that
// it is going, so this lets go of it when the profile says it is closing,
// which comes before the services go. Holding on would touch a freed list
// when the browser closes.
class Reading : public base::SupportsUserData::Data,
                public ReadingListModelObserver,
                public ProfileObserver {
 public:
  explicit Reading(Profile* profile) : profile_(profile) {
    profile_observation_.Observe(profile);
    if (ReadingListModel* model = ModelOf(profile)) {
      observation_.Observe(model);
    }
  }

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override {
    observation_.Reset();
    profile_observation_.Reset();
  }

  // ReadingListModelObserver:
  void ReadingListModelLoaded(const ReadingListModel* model) override {
    // A copy whose entry has left the list meanwhile goes too.
    ReadingListModel* list = ModelOf(profile_);
    if (!list || !list->loaded()) {
      return;
    }
    std::vector<std::string> gone;
    for (const auto [address, copy] :
         profile_->GetPrefs()->GetDict(kReadingCopiesPref)) {
      const GURL url(address);
      if (!url.is_valid() || !list->GetEntryByURL(url)) {
        gone.push_back(address);
      }
    }
    for (const std::string& address : gone) {
      Forget(address);
    }
  }

  void ReadingListDidAddEntry(const ReadingListModel* model,
                              const GURL& url,
                              reading_list::EntrySource source) override {
    if (source != reading_list::ADDED_VIA_CURRENT_APP ||
        !profile_->GetPrefs()->GetBoolean(kReadingKeepCopiesPref)) {
      return;
    }
    if (content::WebContents* contents = OpenTabShowing(profile_, url)) {
      CopyWhenLoaded::Start(profile_, contents, url, /*close_after=*/false);
    }
  }

  void ReadingListDidRemoveEntry(const ReadingListModel* model,
                                 const GURL& url) override {
    Forget(url.spec());
  }

  void ReadingListModelBeingShutdown(const ReadingListModel* model) override {
    observation_.Reset();
  }

  void ReadingListModelBeingDeleted(const ReadingListModel* model) override {
    observation_.Reset();
  }

 private:
  // Takes the copy of the entry at `address` off the disk and off the record.
  void Forget(const std::string& address) {
    ScopedDictPrefUpdate update(profile_->GetPrefs(), kReadingCopiesPref);
    if (const base::DictValue* copy = update->FindDict(address)) {
      const std::string* name = copy->FindString("file");
      if (name && IsCopyName(*name)) {
        DeleteLater(Folder(profile_).AppendASCII(*name));
      }
      update->Remove(address);
    }
  }

  const raw_ptr<Profile> profile_;
  base::ScopedObservation<ReadingListModel, ReadingListModelObserver>
      observation_{this};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
};

}  // namespace

bool ReadingAvailable(Profile* profile) {
  return profile && !profile->IsOffTheRecord() &&
         profile->GetPrefs()->FindPreference(kReadingCopiesPref);
}

void StartReading(Profile* profile) {
  if (!ReadingAvailable(profile) || profile->GetUserData(kReadingKey)) {
    return;
  }
  profile->SetUserData(kReadingKey, std::make_unique<Reading>(profile));
}

bool AddToReadingList(Profile* profile,
                      const GURL& url,
                      const std::string& title) {
  ReadingListModel* model = ReadingAvailable(profile) ? ModelOf(profile) : nullptr;
  if (!model || !model->loaded() || !url.is_valid() ||
      !model->IsUrlSupported(url)) {
    return false;
  }
  StartReading(profile);
  // Already on the list: unread again, and its copy stays (replacing the
  // entry would drop it). A copy it never had is taken now if its page is
  // open.
  if (model->GetEntryByURL(url)) {
    model->SetReadStatusIfExists(url, false);
    if (profile->GetPrefs()->GetBoolean(kReadingKeepCopiesPref) &&
        !profile->GetPrefs()->GetDict(kReadingCopiesPref).FindDict(
            url.spec())) {
      if (content::WebContents* contents = OpenTabShowing(profile, url)) {
        CopyWhenLoaded::Start(profile, contents, url, /*close_after=*/false);
      }
    }
    return true;
  }
  std::string name = title;
  if (name.empty()) {
    if (content::WebContents* contents = OpenTabShowing(profile, url)) {
      name = base::UTF16ToUTF8(contents->GetTitle());
    }
  }
  if (name.empty()) {
    name = url.spec();
  }
  model->AddOrReplaceEntry(url, name, reading_list::ADDED_VIA_CURRENT_APP,
                           /*estimated_read_time=*/std::nullopt,
                           /*creation_time=*/std::nullopt);
  return true;
}

bool AddFrontTabToReadingList(BrowserWindowInterface* browser) {
  TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
  content::WebContents* contents = model ? model->GetActiveWebContents() : nullptr;
  if (!contents) {
    return false;
  }
  return AddToReadingList(browser->GetProfile(),
                          contents->GetLastCommittedURL(),
                          base::UTF16ToUTF8(contents->GetTitle()));
}

base::DictValue ReadingListForPage(Profile* profile) {
  base::DictValue page;
  ReadingListModel* model = ReadingAvailable(profile) ? ModelOf(profile) : nullptr;
  if (!model) {
    page.Set("private", true);
    return page;
  }
  page.Set("loaded", model->loaded());
  page.Set("keep", profile->GetPrefs()->GetBoolean(kReadingKeepCopiesPref));
  const base::DictValue& copies =
      profile->GetPrefs()->GetDict(kReadingCopiesPref);
  std::vector<scoped_refptr<const ReadingListEntry>> entries;
  if (model->loaded()) {
    for (const GURL& url : model->GetKeys()) {
      if (scoped_refptr<const ReadingListEntry> entry =
              model->GetEntryByURL(url)) {
        entries.push_back(std::move(entry));
      }
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const auto& a, const auto& b) {
              return a->CreationTime() > b->CreationTime();
            });
  double bytes = 0;
  base::ListValue list;
  for (const auto& entry : entries) {
    base::DictValue row;
    row.Set("url", entry->URL().spec());
    row.Set("title", entry->Title());
    row.Set("site", std::string(entry->URL().host()));
    // Kept in microseconds since 1970.
    row.Set("added", static_cast<double>(entry->CreationTime() / 1000));
    row.Set("read", entry->IsRead());
    if (const base::DictValue* copy = copies.FindDict(entry->URL().spec())) {
      const std::string* name = copy->FindString("file");
      if (name && IsCopyName(*name)) {
        const double size = copy->FindDouble("size").value_or(0);
        bytes += size;
        row.Set("copy", base::DictValue()
                            .Set("when", copy->FindDouble("when").value_or(0))
                            .Set("size", size));
      }
    }
    list.Append(std::move(row));
  }
  page.Set("entries", std::move(list));
  page.Set("bytes", bytes);
  return page;
}

void KeepReadingCopy(BrowserWindowInterface* browser, const GURL& url) {
  Profile* profile = browser ? browser->GetProfile() : nullptr;
  ReadingListModel* model = ReadingAvailable(profile) ? ModelOf(profile) : nullptr;
  if (!model || !model->loaded() || !model->GetEntryByURL(url) ||
      MastBlocks::Get().IsBlocked(url)) {
    return;
  }
  StartReading(profile);
  if (content::WebContents* contents = OpenTabShowing(profile, url)) {
    if (!contents->WasDiscarded()) {
      CopyWhenLoaded::Start(profile, contents, url, /*close_after=*/false);
      return;
    }
  }
  // Loaded behind the tab in front, copied, closed.
  if (content::WebContents* contents = OpenTabInContainer(
          browser, std::string(), url, /*index=*/-1, /*foreground=*/false)) {
    CopyWhenLoaded::Start(profile, contents, url, /*close_after=*/true);
  }
}

void OpenReadingCopy(BrowserWindowInterface* browser, const GURL& url) {
  Profile* profile = browser ? browser->GetProfile() : nullptr;
  if (!ReadingAvailable(profile)) {
    return;
  }
  const base::DictValue* copy =
      profile->GetPrefs()->GetDict(kReadingCopiesPref).FindDict(url.spec());
  const std::string* name = copy ? copy->FindString("file") : nullptr;
  if (!name || !IsCopyName(*name)) {
    return;
  }
  // A copy is no way around a block: a site blocked now opens as itself, and
  // so shows the block page.
  if (MastBlocks::Get().IsBlocked(url)) {
    OpenTabInContainer(browser, std::string(), url);
    return;
  }
  OpenTabInContainer(
      browser, std::string(),
      net::FilePathToFileURL(Folder(profile).AppendASCII(*name)));
}

}  // namespace mast
