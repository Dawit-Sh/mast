// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_BOOKMARK_SUGGEST_H_
#define MAST_BROWSER_WEBUI_MAST_BOOKMARK_SUGGEST_H_

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class GURL;

namespace mast {

// Where a bookmark might belong: a folder and some tags, each with the
// reason in words.
//
// There is no model in here, and nothing leaves the computer. The
// suggestions come from how the person already files things, in this order:
//
//   1. The site. Other bookmarks from the same site that sit in a folder (or
//      carry a tag) say where this one goes.
//   2. The words. A folder (or a tag) whose bookmarks share this one's words
//      (title, site name, path), rare words counting for more.
//   3. A short built-in list of topics (kTopics in the .cc): well-known
//      sites and plain words for "video", "development", "news" and so on.
//      It gives a tag, and a folder only if the person has one of that name.
//
// Everything is worked out from the facts handed in, so it can be tested
// with made-up bookmarks.

// What is known of one bookmark.
struct BookmarkFacts {
  int64_t id = 0;
  // The site, without "www.".
  std::string host;
  // Its words: lower case, no doubles (BookmarkWords()).
  std::vector<std::string> words;
  // The folder it is in, and whether that is a folder the person made (not
  // the bookmarks bar or "Other bookmarks" themselves).
  int64_t folder = 0;
  bool filed = false;
  std::vector<std::string> tags;
};

struct BookmarkSuggestion {
  // 0: no folder to suggest. A bookmark the person has filed already gets
  // tags only: where they put it is their business.
  int64_t folder = 0;
  std::string folder_why;
  // Tag and reason, best first, at most three.
  std::vector<std::pair<std::string, std::string>> tags;
};

// The site of `url` as BookmarkFacts wants it.
std::string BookmarkHost(const GURL& url);

// The words of a bookmark, from its title and address.
std::vector<std::string> BookmarkWords(std::string_view title, const GURL& url);

class BookmarkSuggester {
 public:
  BookmarkSuggester();
  BookmarkSuggester(const BookmarkSuggester&) = delete;
  BookmarkSuggester& operator=(const BookmarkSuggester&) = delete;
  ~BookmarkSuggester();

  // A folder the person made, by name. Its name counts as words of its own.
  void AddFolder(int64_t id, std::string_view name);
  // Every bookmark there is, the ones to be suggested for included.
  void Add(BookmarkFacts facts);

  // For one bookmark (handed to Add() before). The tags it has are never
  // suggested back to it.
  BookmarkSuggestion For(const BookmarkFacts& target) const;

 private:
  struct Group {
    // How many bookmarks, and in how many of them each word is.
    int size = 0;
    std::map<std::string, int> words;
    // The words of its own name.
    std::set<std::string> name;
  };

  static void Named(Group* group,
                    std::map<std::string, int>* spread,
                    std::string_view name);
  static void Count(Group* group,
                    std::map<std::string, int>* spread,
                    const std::vector<std::string>& words);

  // The best of `groups` for `words`, if any is good enough; `matched` gets
  // the words that spoke for it.
  template <typename Key>
  bool Best(const std::map<Key, Group>& groups,
            const std::map<std::string, int>& spread,
            const std::vector<std::string>& words,
            const std::vector<Key>& not_these,
            Key* best,
            std::vector<std::string>* matched) const;

  std::vector<BookmarkFacts> all_;
  std::map<std::string, std::vector<size_t>> by_host_;
  std::map<int64_t, Group> folders_;
  std::map<std::string, Group> tags_;
  // In how many folders (tags) a word is at all.
  std::map<std::string, int> folder_spread_;
  std::map<std::string, int> tag_spread_;
  // A folder by its name in lower case.
  std::map<std::string, int64_t> folder_names_;
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_BOOKMARK_SUGGEST_H_
