// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_bookmark_suggest.h"

#include <algorithm>
#include <cmath>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "url/gurl.h"

namespace mast {

namespace {

constexpr size_t kMaxWords = 24;
constexpr size_t kMaxTags = 3;
// What a folder or a tag must reach on words alone (see Best()).
constexpr double kEnough = 0.6;

// Words that say nothing about what a page is about. A space after each.
constexpr std::string_view kStop =
    "the and for with from that this you your how what why are not was has "
    "have can will its our out get use using com org net www http https html "
    "htm php asp aspx jsp index home page new all one two more about into "
    "www2 amp utm ref src id en us ";

struct Topic {
  std::string_view name;
  // Sites and words, a space after each. A site covers its subdomains.
  std::string_view sites;
  std::string_view words;
};

// Deck's short list. It is a last resort, after the person's own habits, and
// it gives a tag; a folder only when the person has one of that very name.
constexpr Topic kTopics[] = {
    {"development",
     "github.com gitlab.com codeberg.org bitbucket.org stackoverflow.com "
     "developer.mozilla.org npmjs.com crates.io pypi.org docs.rs "
     "learn.microsoft.com source.chromium.org pkg.go.dev ",
     "api sdk compiler programming developer framework repository rust python "
     "javascript typescript golang kotlin docker kubernetes git "},
    {"video",
     "youtube.com youtu.be vimeo.com twitch.tv dailymotion.com netflix.com ",
     "video trailer episode film movie "},
    {"news",
     "bbc.com bbc.co.uk reuters.com apnews.com theguardian.com nytimes.com "
     "aljazeera.com news.ycombinator.com ",
     "news headline "},
    {"shopping", "amazon.com ebay.com aliexpress.com etsy.com ",
     "shop store price cart "},
    {"social",
     "x.com twitter.com facebook.com instagram.com linkedin.com reddit.com "
     "mastodon.social threads.net bsky.app tiktok.com ",
     ""},
    {"reference",
     "wikipedia.org wiktionary.org britannica.com archive.org ",
     "encyclopedia dictionary reference manual documentation docs wiki "},
    {"music",
     "spotify.com bandcamp.com soundcloud.com music.apple.com "
     "music.youtube.com last.fm ",
     "music album song playlist lyrics "},
    {"design", "figma.com dribbble.com behance.net fonts.google.com ",
     "design typography font typeface palette "},
    {"mail",
     "mail.google.com outlook.live.com outlook.office.com mail.proton.me ",
     "inbox webmail "},
    {"learning", "coursera.org edx.org khanacademy.org udemy.com ",
     "course tutorial lesson lecture "},
    {"research",
     "arxiv.org scholar.google.com jstor.org pubmed.ncbi.nlm.nih.gov "
     "nature.com sciencedirect.com ",
     "paper study journal thesis research "},
    {"books", "goodreads.com gutenberg.org openlibrary.org ",
     "book novel ebook epub "},
    {"food", "", "recipe cooking baking "},
    {"travel", "booking.com airbnb.com tripadvisor.com ",
     "flight hotel travel itinerary "},
    {"money", "paypal.com wise.com ", "bank invoice budget tax "},
    {"jobs", "upwork.com indeed.com glassdoor.com ",
     "job career resume hiring "},
    {"ai", "claude.ai chatgpt.com huggingface.co anthropic.com openai.com ",
     "llm prompt "},
    {"games", "store.steampowered.com itch.io epicgames.com gog.com ",
     "game gaming walkthrough "},
    {"maps", "openstreetmap.org maps.google.com ", "map directions "},
};

// True if `list` (a space after each entry) has `word`.
bool Listed(std::string_view list, std::string_view word) {
  if (word.empty()) {
    return false;
  }
  size_t at = 0;
  while ((at = list.find(word, at)) != std::string_view::npos) {
    const bool starts = at == 0 || list[at - 1] == ' ';
    const size_t end = at + word.size();
    if (starts && end < list.size() && list[end] == ' ') {
      return true;
    }
    at = end;
  }
  return false;
}

// "recipes" and "recipe" are one word. Nothing cleverer than that.
std::string Stem(std::string word) {
  if (word.size() >= 5 && word.back() == 's' &&
      !base::EndsWith(word, "ss") && !base::EndsWith(word, "us") &&
      !base::EndsWith(word, "is")) {
    word.pop_back();
  }
  return word;
}

// The words of a piece of text: runs of letters and digits, lower case.
// Letters outside ASCII stay as they are and hold a word together.
void AddWords(std::string_view text, std::vector<std::string>* words) {
  std::string word;
  int digits = 0;
  auto done = [&] {
    const bool ascii = base::IsStringASCII(word);
    if (word.size() >= (ascii ? 3u : 2u) && word.size() <= 40 &&
        digits * 2 <= static_cast<int>(word.size()) &&
        !Listed(kStop, word)) {
      std::string stem = ascii ? Stem(word) : word;
      if (words->size() < kMaxWords && !std::ranges::contains(*words, stem)) {
        words->push_back(std::move(stem));
      }
    }
    word.clear();
    digits = 0;
  };
  for (const char c : text) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte >= 0x80 || base::IsAsciiAlpha(c)) {
      word.push_back(base::ToLowerASCII(c));
    } else if (base::IsAsciiDigit(c)) {
      word.push_back(c);
      ++digits;
    } else {
      done();
    }
  }
  done();
}

std::string Lower(std::string_view name) {
  return base::ToLowerASCII(
      base::TrimWhitespaceASCII(name, base::TRIM_ALL));
}

std::string Join(const std::vector<std::string>& words) {
  return base::JoinString(words, ", ");
}

// "1 other bookmark" / "3 other bookmarks".
std::string Others(int count) {
  return base::NumberToString(count) +
         (count == 1 ? " other bookmark" : " other bookmarks");
}

// The topic of a bookmark and what says so, or null.
const Topic* TopicOf(const BookmarkFacts& facts, std::string* why) {
  for (const Topic& topic : kTopics) {
    // The site, or a site it is a part of ("docs.github.com" of
    // "github.com").
    std::string_view host = facts.host;
    while (!host.empty()) {
      if (Listed(topic.sites, host)) {
        *why = facts.host + " is a well-known site for it";
        return &topic;
      }
      const size_t dot = host.find('.');
      if (dot == std::string_view::npos) {
        break;
      }
      host.remove_prefix(dot + 1);
    }
  }
  for (const Topic& topic : kTopics) {
    for (const std::string& word : facts.words) {
      if (Listed(topic.words, word) || word == topic.name) {
        *why = "the word \"" + word + "\" is in it";
        return &topic;
      }
    }
  }
  return nullptr;
}

}  // namespace

std::string BookmarkHost(const GURL& url) {
  if (!url.is_valid() || !url.has_host()) {
    return std::string();
  }
  std::string host = base::ToLowerASCII(url.host());
  if (base::StartsWith(host, "www.")) {
    host.erase(0, 4);
  }
  return host;
}

std::vector<std::string> BookmarkWords(std::string_view title,
                                       const GURL& url) {
  std::vector<std::string> words;
  AddWords(title, &words);
  if (url.is_valid()) {
    // The site's name without its ending ("github" of "github.com").
    const std::string host = BookmarkHost(url);
    const size_t last = host.rfind('.');
    AddWords(last == std::string::npos ? std::string_view(host)
                                       : std::string_view(host).substr(0, last),
             &words);
    const std::string path(url.path());
    AddWords(std::string_view(path).substr(0, 200), &words);
  }
  return words;
}

BookmarkSuggester::BookmarkSuggester() = default;
BookmarkSuggester::~BookmarkSuggester() = default;

// static
void BookmarkSuggester::Named(Group* group,
                              std::map<std::string, int>* spread,
                              std::string_view name) {
  std::vector<std::string> words;
  AddWords(name, &words);
  for (std::string& word : words) {
    if (!group->name.contains(word) && !group->words.contains(word)) {
      ++(*spread)[word];
    }
    group->name.insert(std::move(word));
  }
}

// static
void BookmarkSuggester::Count(Group* group,
                              std::map<std::string, int>* spread,
                              const std::vector<std::string>& words) {
  ++group->size;
  for (const std::string& word : words) {
    if (!group->name.contains(word) && !group->words.contains(word)) {
      ++(*spread)[word];
    }
    ++group->words[word];
  }
}

void BookmarkSuggester::AddFolder(int64_t id, std::string_view name) {
  const std::string key = Lower(name);
  if (key.empty()) {
    return;
  }
  // Of two folders with one name, the first counts.
  folder_names_.emplace(key, id);
  Named(&folders_[id], &folder_spread_, name);
}

void BookmarkSuggester::Add(BookmarkFacts facts) {
  if (!facts.host.empty()) {
    by_host_[facts.host].push_back(all_.size());
  }
  if (facts.filed) {
    Count(&folders_[facts.folder], &folder_spread_, facts.words);
  }
  for (const std::string& tag : facts.tags) {
    Group& group = tags_[tag];
    if (group.size == 0) {
      Named(&group, &tag_spread_, tag);
    }
    Count(&group, &tag_spread_, facts.words);
  }
  all_.push_back(std::move(facts));
}

// A group's score for a bookmark: for each of the bookmark's words, the share
// of the group's bookmarks that have it (a word of the group's own name
// counts in full), times how rare the word is among the groups. A word that
// only one bookmark of the group has is no habit and does not count.
template <typename Key>
bool BookmarkSuggester::Best(const std::map<Key, Group>& groups,
                             const std::map<std::string, int>& spread,
                             const std::vector<std::string>& words,
                             const std::vector<Key>& not_these,
                             Key* best,
                             std::vector<std::string>* matched) const {
  double best_score = 0;
  const double count = static_cast<double>(groups.size());
  for (const auto& [key, group] : groups) {
    if (std::ranges::contains(not_these, key)) {
      continue;
    }
    double score = 0;
    std::vector<std::pair<double, std::string>> spoke;
    for (const std::string& word : words) {
      double share = 0;
      if (group.name.contains(word)) {
        share = 1;
      } else {
        const auto it = group.words.find(word);
        if (it == group.words.end() || it->second < 2) {
          continue;
        }
        share = static_cast<double>(it->second) / group.size;
      }
      const auto in = spread.find(word);
      const double rare = std::log(
          1.0 + count / (in == spread.end() ? 1 : std::max(1, in->second)));
      score += share * rare;
      spoke.emplace_back(share * rare, word);
    }
    if (score > best_score) {
      best_score = score;
      *best = key;
      std::stable_sort(spoke.begin(), spoke.end(),
                       [](const auto& a, const auto& b) {
                         return a.first > b.first;
                       });
      matched->clear();
      for (size_t i = 0; i < spoke.size() && i < 3; ++i) {
        matched->push_back(spoke[i].second);
      }
    }
  }
  return best_score >= kEnough;
}

BookmarkSuggestion BookmarkSuggester::For(const BookmarkFacts& target) const {
  BookmarkSuggestion out;
  auto has_tag = [&](const std::string& tag) {
    return std::ranges::contains(target.tags, tag) ||
           std::ranges::any_of(out.tags, [&](const auto& suggested) {
             return suggested.first == tag;
           });
  };
  auto add_tag = [&](const std::string& tag, std::string why) {
    if (out.tags.size() < kMaxTags && !tag.empty() && !has_tag(tag)) {
      out.tags.emplace_back(tag, std::move(why));
    }
  };

  // 1. The site: where its other bookmarks are, and what they carry.
  std::map<int64_t, int> folder_votes;
  std::map<std::string, int> tag_votes;
  const auto site = by_host_.find(target.host);
  if (!target.host.empty() && site != by_host_.end()) {
    for (const size_t index : site->second) {
      const BookmarkFacts& other = all_[index];
      if (other.id == target.id) {
        continue;
      }
      if (other.filed) {
        ++folder_votes[other.folder];
      }
      for (const std::string& tag : other.tags) {
        ++tag_votes[tag];
      }
    }
  }
  if (!target.filed) {
    int most = 0;
    for (const auto& [folder, votes] : folder_votes) {
      if (votes > most) {
        most = votes;
        out.folder = folder;
      }
    }
    if (most > 0) {
      out.folder_why = Others(most) + " from " + target.host +
                       (most == 1 ? " is in it" : " are in it");
    }
  }
  std::vector<std::pair<int, std::string>> by_votes;
  for (const auto& [tag, votes] : tag_votes) {
    by_votes.emplace_back(votes, tag);
  }
  std::stable_sort(by_votes.begin(), by_votes.end(),
                   [](const auto& a, const auto& b) {
                     return a.first > b.first;
                   });
  for (const auto& [votes, tag] : by_votes) {
    add_tag(tag, Others(votes) + " from " + target.host +
                     (votes == 1 ? " has it" : " have it"));
  }

  // 2. The words.
  std::vector<std::string> matched;
  if (!target.filed && out.folder == 0) {
    int64_t folder = 0;
    if (Best(folders_, folder_spread_, target.words, {}, &folder, &matched)) {
      out.folder = folder;
      out.folder_why = "it shares words with that folder: " + Join(matched);
    }
  }
  std::vector<std::string> not_these = target.tags;
  for (const auto& suggested : out.tags) {
    not_these.push_back(suggested.first);
  }
  while (out.tags.size() < kMaxTags) {
    std::string tag;
    if (!Best(tags_, tag_spread_, target.words, not_these, &tag, &matched)) {
      break;
    }
    not_these.push_back(tag);
    add_tag(tag, "it shares words with bookmarks that have it: " +
                     Join(matched));
  }

  // 3. Deck's short list.
  std::string why;
  if (const Topic* topic = TopicOf(target, &why)) {
    const std::string name(topic->name);
    add_tag(name, why);
    const auto folder = folder_names_.find(name);
    if (!target.filed && out.folder == 0 && folder != folder_names_.end()) {
      out.folder = folder->second;
      out.folder_why = why;
    }
  }
  return out;
}

}  // namespace mast
