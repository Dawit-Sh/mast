// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_RSS_H_
#define MAST_BROWSER_WEBUI_MAST_RSS_H_

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "url/gurl.h"

namespace data_decoder {
class DataDecoder;
}

namespace mast {

// Feeds: the sites a person follows by RSS or Atom, and what they published
// (chrome://<host>/feeds, mast/browser/webui/mast_rss_handler.h).
//
// One store per profile, kept in one file in the profile ("<Name>
// Feeds.json"). It asks the sites only while a feeds page is open or when
// asked to: a person who never opens the page pays nothing for it.
//
// What a site sends is not trusted:
//   - it is fetched without cookies, at most kLargestFeed bytes, and never
//     from a blocked site (a redirect to one ends the fetch);
//   - the XML is parsed in a sandboxed helper process (data_decoder), never
//     here; this code only walks the tree of values that comes back;
//   - titles and summaries are kept as plain text (tags taken out), and the
//     page shows them as text;
//   - only http and https links are kept.

// One published thing.
struct RssItem {
  RssItem();
  RssItem(const RssItem&);
  RssItem(RssItem&&);
  RssItem& operator=(const RssItem&);
  RssItem& operator=(RssItem&&);
  ~RssItem();

  std::string key;      // ours, made once: what the page names it by
  std::string id;       // the feed's own id for it (guid, id, or the link)
  std::string title;
  std::string link;     // http or https, or empty
  std::string summary;  // plain text, cut short
  double date = 0;      // ms since 1970: the feed's date, or when first seen
  bool read = false;
};

// What one fetch of a feed found.
struct RssParsed {
  RssParsed();
  RssParsed(RssParsed&&);
  RssParsed& operator=(RssParsed&&);
  ~RssParsed();

  bool is_feed = false;
  std::string title;
  std::string site;  // the site's own page, http or https, or empty
  std::vector<RssItem> items;  // as the feed lists them, without keys
};

// Reads a feed out of the tree data_decoder made of its XML (RSS 2.0 and
// 0.9x, RSS 1.0 (RDF), Atom). `base` is where it came from: links that are
// not whole are made whole against it. `now` dates what has no date.
RssParsed ParseFeedTree(const base::Value& root, const GURL& base, double now);

// Markup to plain text: tags out, the common entities read, scripts and
// styles dropped, white space folded, cut at `most` bytes on a whole
// character.
std::string RssPlainText(std::string_view markup, size_t most);

// The feed a web page names in its head (<link rel="alternate"
// type="application/rss+xml" href="...">), made whole against `page`. Empty
// if it names none.
GURL RssFeedNamedBy(std::string_view html, const GURL& page);

// The feed addresses in an OPML list's tree (outline xmlUrl="..."), with the
// names it gives them.
std::vector<std::pair<GURL, std::string>> RssFeedsInOpml(
    const base::Value& root);

class RssStore : public base::SupportsUserData::Data, public ProfileObserver {
 public:
  class Observer : public base::CheckedObserver {
   public:
    // Feeds, items or what is being checked changed.
    virtual void OnFeedsChanged() = 0;
  };

  // How an add ended: `id` of the feed (new, or the one already there), or
  // `error`, a sentence for the person.
  using AddCallback =
      base::OnceCallback<void(const std::string& id, const std::string& error)>;

  // The profile's store; null where there is none (a private window).
  static RssStore* For(Profile* profile);

  explicit RssStore(Profile* profile);
  RssStore(const RssStore&) = delete;
  RssStore& operator=(const RssStore&) = delete;
  ~RssStore() override;

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // The file has been read.
  bool loaded() const { return loaded_; }

  // Everything, for the page: {loaded, checking, feeds: [{id, title, url,
  // site, unread, count, checked, error, busy}], items: [{key, feed, title,
  // link, summary, date, read}], more}. Items newest first.
  base::DictValue State() const;

  // Adds the feed at `url`: a feed, or a page that names its feed.
  void Add(const GURL& url, AddCallback done);
  // Adds every feed of an OPML list (its text). Answers how many were added
  // (the ones already there are not counted), or -1 if it is not such a list.
  void Import(const std::string& opml, base::OnceCallback<void(int)> done);
  void Remove(const std::string& feed_id);
  void Rename(const std::string& feed_id, const std::string& title);

  // Asks the feed's site what is new; with no id, every feed. A feed asked
  // less than a quarter of an hour ago is left alone unless `even_if_fresh`.
  void Check(const std::string& feed_id, bool even_if_fresh);

  void MarkRead(const std::vector<std::string>& keys, bool read);
  // Every item of the feed, or of every feed with no id.
  void MarkAllRead(const std::string& feed_id);

  // The item with this key, or null.
  const RssItem* Find(const std::string& key) const;

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override;

 private:
  class Fetch;
  struct Feed;

  Feed* FeedOf(const std::string& id);
  Feed* FeedAt(const GURL& url);
  void OnRead(std::string json);
  void Changed(bool save);
  void Save();
  void Next();
  void OnFetched(Fetch* fetch);
  void OnOpml(base::OnceCallback<void(int)> done,
              base::expected<base::Value, std::string> tree);
  data_decoder::DataDecoder* Decoder();

  const raw_ptr<Profile> profile_;
  const base::FilePath file_;
  scoped_refptr<base::SequencedTaskRunner> files_;
  bool loaded_ = false;
  bool closing_ = false;
  std::vector<std::unique_ptr<Feed>> feeds_;
  // Feeds waiting to be asked, and the fetches under way.
  std::vector<std::string> waiting_;
  std::vector<std::unique_ptr<Fetch>> fetches_;
  // What was asked before the file had been read.
  std::vector<base::OnceClosure> when_loaded_;
  // The helper process that parses, kept while there is something to parse.
  std::unique_ptr<data_decoder::DataDecoder> decoder_;
  base::OneShotTimer save_timer_;
  base::ObserverList<Observer> observers_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  base::WeakPtrFactory<RssStore> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_RSS_H_
