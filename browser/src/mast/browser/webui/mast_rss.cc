// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_rss.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "content/public/browser/storage_partition.h"
#include "mast/browser/mast_blocks.h"
#include "mast/common/mast_product.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "net/url_request/redirect_info.h"
#include "services/data_decoder/public/cpp/data_decoder.h"
#include "services/data_decoder/public/cpp/safe_xml_parser.h"
#include "services/data_decoder/public/mojom/xml_parser.mojom.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "third_party/re2/src/re2/re2.h"

namespace mast {

namespace {

using data_decoder::mojom::XmlParser;

const char kStoreKey[] = "mast_rss_store";

// The most a site may send for one feed.
constexpr size_t kLargestFeed = 2 * 1024 * 1024;
// The most of a page that is read for the feed it names.
constexpr size_t kMostPage = 512 * 1024;
constexpr size_t kMostFeeds = 200;
// Items kept for a feed, and items sent to the page in all.
constexpr size_t kMostItems = 100;
constexpr size_t kMostListed = 2000;
constexpr size_t kMostTitle = 300;
constexpr size_t kMostSummary = 400;
constexpr size_t kMostLink = 2048;
constexpr size_t kMostId = 512;
// Sites asked at the same time.
constexpr size_t kAtOnce = 3;
// A feed asked this lately is not asked again by itself.
constexpr base::TimeDelta kFresh = base::Minutes(15);
constexpr base::TimeDelta kAnswerWithin = base::Seconds(25);
constexpr base::TimeDelta kSaveAfter = base::Milliseconds(800);
// The helper process that parses goes this long after the last use.
constexpr base::TimeDelta kDecoderIdle = base::Seconds(30);
constexpr int kDeepest = 12;

constexpr net::NetworkTrafficAnnotationTag kAnnotation =
    net::DefineNetworkTrafficAnnotation("mast_feeds_fetch", R"(
      semantics {
        sender: "Feeds"
        description:
          "Asks a site a person follows on the Feeds page for its feed (RSS "
          "or Atom), to list what it published."
        trigger:
          "Adding a feed, pressing Check now, or having the Feeds page "
          "open (each feed at most every quarter of an hour). Never while "
          "no Feeds page is open."
        data: "The feed's address. No cookies."
        destination: WEBSITE
      }
      policy {
        cookies_allowed: NO
        setting: "Removing a feed from the Feeds page stops its requests."
        policy_exception_justification: "Not implemented."
      })");

double NowMs() {
  return base::Time::Now().InMillisecondsFSinceUnixEpoch();
}

std::string NewKey() {
  return base::StringPrintf("%016llx",
                            static_cast<unsigned long long>(base::RandUint64()));
}

std::string Cut(std::string_view text, size_t most) {
  return std::string(base::TruncateUTF8ToByteSize(text, most));
}

// --- The tree data_decoder makes of XML -----------------------------------

// The tag without its prefix: "atom:link" -> "link".
std::string_view Local(std::string_view tag) {
  const size_t colon = tag.rfind(':');
  return colon == std::string_view::npos ? tag : tag.substr(colon + 1);
}

// The tag of an element; null for text and anything else.
const std::string* TagOf(const base::Value& node) {
  const base::DictValue* dict = node.GetIfDict();
  if (!dict) {
    return nullptr;
  }
  const std::string* type = dict->FindString(XmlParser::kTypeKey);
  if (!type || *type != XmlParser::kElementType) {
    return nullptr;
  }
  return dict->FindString(XmlParser::kTagKey);
}

const base::ListValue* ChildrenOf(const base::Value& node) {
  const base::DictValue* dict = node.GetIfDict();
  return dict ? dict->FindList(XmlParser::kChildrenKey) : nullptr;
}

// The first child element called `tag`: by its whole name if there is one,
// else by its name without the prefix ("entry" finds "atom:entry").
const base::Value* Child(const base::Value& node, std::string_view tag) {
  const base::ListValue* children = ChildrenOf(node);
  if (!children) {
    return nullptr;
  }
  const base::Value* loose = nullptr;
  for (const base::Value& child : *children) {
    const std::string* name = TagOf(child);
    if (!name) {
      continue;
    }
    if (*name == tag) {
      return &child;
    }
    if (!loose && Local(*name) == tag) {
      loose = &child;
    }
  }
  return loose;
}

// Every child element called `tag`, with or without a prefix.
std::vector<const base::Value*> Each(const base::Value& node,
                                     std::string_view tag) {
  std::vector<const base::Value*> found;
  if (const base::ListValue* children = ChildrenOf(node)) {
    for (const base::Value& child : *children) {
      const std::string* name = TagOf(child);
      if (name && Local(*name) == tag) {
        found.push_back(&child);
      }
    }
  }
  return found;
}

// Tags inside a word or a sentence: taking them out leaves no gap.
constexpr std::string_view kInlineTags[] = {
    "a", "b", "i", "em", "strong", "span", "code", "u", "s", "sup",
    "sub", "small", "mark", "abbr", "cite", "q", "font", "wbr",
};

void GatherText(const base::Value& node,
                int depth,
                size_t most,
                std::string* out) {
  const base::DictValue* dict = node.GetIfDict();
  if (!dict || depth > kDeepest || out->size() >= most) {
    return;
  }
  const std::string* type = dict->FindString(XmlParser::kTypeKey);
  if (!type) {
    return;
  }
  if (*type == XmlParser::kTextNodeType || *type == XmlParser::kCDataNodeType) {
    if (const std::string* text = dict->FindString(XmlParser::kTextKey)) {
      out->append(*text, 0, most - out->size());
    }
    return;
  }
  if (const base::ListValue* children = dict->FindList(XmlParser::kChildrenKey)) {
    for (const base::Value& child : *children) {
      GatherText(child, depth + 1, most, out);
      // A paragraph or a line ends where its element does; a bold word in the
      // middle of a sentence does not.
      const std::string* tag = TagOf(child);
      if (tag && !std::ranges::contains(kInlineTags, Local(*tag))) {
        out->push_back(' ');
      }
    }
  }
}

// All the text inside `node` (null: none), at most `most` bytes or so.
std::string TextOf(const base::Value* node, size_t most = 64 * 1024) {
  std::string text;
  if (node) {
    GatherText(*node, 0, most, &text);
  }
  return text;
}

// A whole http or https address made of `text` against `base`, or empty.
std::string WebLink(std::string_view text, const GURL& base) {
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(text, base::TRIM_ALL);
  if (trimmed.empty() || trimmed.size() > kMostLink) {
    return std::string();
  }
  const GURL url = base.is_valid() ? base.Resolve(trimmed) : GURL(trimmed);
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS() &&
                 url.spec().size() <= kMostLink
             ? url.spec()
             : std::string();
}

// Atom: the link to the page itself (rel "alternate", or no rel), not the
// one to the feed (rel "self") or to a file.
std::string AtomLink(const base::Value& node, const GURL& base) {
  for (const base::Value* link : Each(node, "link")) {
    const std::string rel = data_decoder::GetXmlElementAttribute(*link, "rel");
    if (rel.empty() || rel == "alternate") {
      const std::string found =
          WebLink(data_decoder::GetXmlElementAttribute(*link, "href"), base);
      if (!found.empty()) {
        return found;
      }
    }
  }
  return std::string();
}

// The date in `text` as ms since 1970, or 0 if it is none. One later than
// tomorrow (a site's clock, a mistake) counts as none: it would sit on top
// of the list for good.
// "2026-12-25T10:30:00.123+03:00", the way Atom writes a date, read by hand:
// the general reader below does not take every form of it.
bool IsoDate(const std::string& text, base::Time* time) {
  static const base::NoDestructor<re2::RE2> kIso(
      "(\\d{4})-(\\d{2})-(\\d{2})[Tt ](\\d{2}):(\\d{2})(?::(\\d{2}))?"
      "(?:[.,]\\d{1,9})?\\s*(?:([Zz])|([+-])(\\d{2}):?(\\d{2}))?");
  int year = 0, month = 0, day = 0, hour = 0, minute = 0;
  std::string second, zulu, sign, off_hours, off_minutes;
  if (!re2::RE2::FullMatch(text, *kIso, &year, &month, &day, &hour, &minute,
                           &second, &zulu, &sign, &off_hours, &off_minutes)) {
    return false;
  }
  base::Time::Exploded parts = {};
  parts.year = year;
  parts.month = month;
  parts.day_of_month = day;
  parts.hour = hour;
  parts.minute = minute;
  int seconds = 0;
  if (!second.empty() && !base::StringToInt(second, &seconds)) {
    return false;
  }
  parts.second = std::min(seconds, 59);
  if (!base::Time::FromUTCExploded(parts, time)) {
    return false;
  }
  if (!sign.empty()) {
    int hours = 0, minutes = 0;
    if (!base::StringToInt(off_hours, &hours) ||
        !base::StringToInt(off_minutes, &minutes) || hours > 14 ||
        minutes > 59) {
      return false;
    }
    const base::TimeDelta offset = base::Hours(hours) + base::Minutes(minutes);
    *time = sign == "+" ? *time - offset : *time + offset;
  }
  return true;
}

double DateOf(const std::string& text, double now) {
  const std::string trimmed(base::TrimWhitespaceASCII(text, base::TRIM_ALL));
  base::Time time;
  if (trimmed.empty() || trimmed.size() > 64 ||
      (!IsoDate(trimmed, &time) &&
       !base::Time::FromUTCString(trimmed.c_str(), &time)) ||
      time.is_null()) {
    return 0;
  }
  const double ms = time.InMillisecondsFSinceUnixEpoch();
  return ms <= 0 || ms > now + 24 * 3600 * 1000.0 ? 0 : ms;
}

bool StartsWithNoCase(std::string_view text, std::string_view start) {
  return base::StartsWith(text, start, base::CompareCase::INSENSITIVE_ASCII);
}

// Where `what` (lower case) is in `text` from `from` on, whatever the
// capitals; npos if nowhere.
size_t FindNoCase(std::string_view text, std::string_view what, size_t from) {
  if (from >= text.size()) {
    return std::string_view::npos;
  }
  const auto it = std::search(
      text.begin() + from, text.end(), what.begin(), what.end(),
      [](char a, char b) { return base::ToLowerASCII(a) == b; });
  return it == text.end() ? std::string_view::npos
                          : static_cast<size_t>(it - text.begin());
}

// The entities that are common in feeds besides the numbered ones.
struct Entity {
  const char* name;
  const char* text;
};
constexpr Entity kEntities[] = {
    {"amp", "&"},        {"lt", "<"},          {"gt", ">"},
    {"quot", "\""},      {"apos", "'"},        {"nbsp", " "},
    {"mdash", "\xE2\x80\x94"}, {"ndash", "\xE2\x80\x93"},
    {"hellip", "\xE2\x80\xA6"}, {"lsquo", "\xE2\x80\x98"},
    {"rsquo", "\xE2\x80\x99"}, {"ldquo", "\xE2\x80\x9C"},
    {"rdquo", "\xE2\x80\x9D"}, {"copy", "\xC2\xA9"},
    {"reg", "\xC2\xAE"},  {"trade", "\xE2\x84\xA2"},
    {"euro", "\xE2\x82\xAC"}, {"laquo", "\xC2\xAB"},
    {"raquo", "\xC2\xBB"}, {"middot", "\xC2\xB7"},
    {"bull", "\xE2\x80\xA2"},
};

// What an entity (the text between & and ;) stands for; empty if unknown.
std::string EntityText(std::string_view name) {
  if (name.size() > 1 && name[0] == '#') {
    uint32_t code = 0;
    const bool hex = name[1] == 'x' || name[1] == 'X';
    const bool ok = hex ? base::HexStringToUInt(name.substr(2), &code)
                        : base::StringToUint(name.substr(1), &code);
    if (!ok || code == 0 || code > 0x10FFFF ||
        !base::IsValidCharacter(static_cast<base_icu::UChar32>(code))) {
      return std::string();
    }
    if (code < 0x20 || code == 0xA0 || code == 0x7F) {
      return " ";
    }
    std::string text;
    base::WriteUnicodeCharacter(static_cast<base_icu::UChar32>(code), &text);
    return text;
  }
  for (const Entity& entity : kEntities) {
    if (name == entity.name) {
      return entity.text;
    }
  }
  return std::string();
}

// --- The file ---------------------------------------------------------------

std::string ReadStore(base::FilePath path) {
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(path, &text, 64 * 1024 * 1024)) {
    text.clear();
  }
  return text;
}

void WriteStore(base::FilePath path, std::string json) {
  base::ImportantFileWriter::WriteFileAtomically(path, json);
}

// A file that could not be read is put aside, not written over.
void PutAside(base::FilePath path) {
  base::Move(path, path.InsertBeforeExtensionASCII(" (could not be read)"));
}

}  // namespace

RssItem::RssItem() = default;
RssItem::RssItem(const RssItem&) = default;
RssItem::RssItem(RssItem&&) = default;
RssItem& RssItem::operator=(const RssItem&) = default;
RssItem& RssItem::operator=(RssItem&&) = default;
RssItem::~RssItem() = default;

RssParsed::RssParsed() = default;
RssParsed::RssParsed(RssParsed&&) = default;
RssParsed& RssParsed::operator=(RssParsed&&) = default;
RssParsed::~RssParsed() = default;

std::string RssPlainText(std::string_view in, size_t most) {
  std::string out;
  bool gap = false;  // white space is owed before the next character
  // A long page is not walked to its end for a few hundred bytes of text.
  const size_t stop = std::min(in.size(), most * 16 + 64 * 1024);
  size_t i = 0;
  while (i < stop && out.size() < most + 4) {
    const char c = in[i];
    if (c == '<' && i + 1 < in.size() &&
        (base::IsAsciiAlpha(in[i + 1]) || in[i + 1] == '/' ||
         in[i + 1] == '!' || in[i + 1] == '?')) {
      const size_t end = in.find('>', i + 1);
      if (end == std::string_view::npos) {
        break;  // a tag that never ends: what follows is not text
      }
      std::string_view name = in.substr(i + 1, end - i - 1);
      const bool closing = !name.empty() && name[0] == '/';
      if (closing) {
        name.remove_prefix(1);
      }
      size_t letters = 0;
      while (letters < name.size() && base::IsAsciiAlphaNumeric(name[letters])) {
        ++letters;
      }
      const std::string tag = base::ToLowerASCII(name.substr(0, letters));
      i = end + 1;
      // What a script or a style holds is not text.
      if ((tag == "script" || tag == "style") && !closing) {
        const size_t close = FindNoCase(in, "</" + tag, i);
        if (close == std::string_view::npos) {
          break;
        }
        const size_t after = in.find('>', close);
        if (after == std::string_view::npos) {
          break;
        }
        i = after + 1;
      }
      if (!std::ranges::contains(kInlineTags, std::string_view(tag))) {
        gap = true;
      }
      continue;
    }
    std::string piece;
    if (c == '&') {
      const size_t semi = in.find(';', i + 1);
      if (semi != std::string_view::npos && semi - i <= 10) {
        piece = EntityText(in.substr(i + 1, semi - i - 1));
        if (!piece.empty()) {
          i = semi + 1;
        }
      }
    }
    if (piece.empty()) {
      piece.assign(1, c);
      ++i;
    }
    if (piece.size() == 1 && (base::IsAsciiWhitespace(piece[0]) ||
                              static_cast<unsigned char>(piece[0]) < 0x20)) {
      gap = true;
      continue;
    }
    if (gap && !out.empty()) {
      out.push_back(' ');
    }
    gap = false;
    out.append(piece);
  }
  if (!base::IsStringUTF8AllowingNoncharacters(out)) {
    return std::string();
  }
  return Cut(out, most);
}

GURL RssFeedNamedBy(std::string_view html, const GURL& page) {
  static const base::NoDestructor<re2::RE2> kLink(
      "(?i)(<link\\b[^>]{0,1000}>)");
  static const base::NoDestructor<re2::RE2> kRel(
      "(?i)\\brel\\s*=\\s*[\"']?[^\"'>]*\\balternate\\b");
  static const base::NoDestructor<re2::RE2> kType(
      "(?i)\\btype\\s*=\\s*[\"']?\\s*application/(?:rss|atom)\\+xml");
  static const base::NoDestructor<re2::RE2> kHref(
      "(?i)\\bhref\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'>]+))");
  std::string_view rest = html.substr(0, kMostPage);
  std::string_view tag;
  for (int seen = 0; seen < 400 && re2::RE2::FindAndConsume(&rest, *kLink, &tag);
       ++seen) {
    if (!re2::RE2::PartialMatch(tag, *kRel) ||
        !re2::RE2::PartialMatch(tag, *kType)) {
      continue;
    }
    std::string a, b, c;
    if (!re2::RE2::PartialMatch(tag, *kHref, &a, &b, &c)) {
      continue;
    }
    std::string href = !a.empty() ? a : !b.empty() ? b : c;
    base::ReplaceSubstringsAfterOffset(&href, 0, "&amp;", "&");
    const GURL found(WebLink(href, page));
    if (found.is_valid()) {
      return found;
    }
  }
  return GURL();
}

RssParsed ParseFeedTree(const base::Value& root, const GURL& base, double now) {
  RssParsed parsed;
  const std::string* tag = TagOf(root);
  if (!tag) {
    return parsed;
  }
  const std::string_view kind = Local(*tag);
  const base::Value* head = nullptr;
  std::vector<const base::Value*> entries;
  bool atom = false;
  if (kind == "rss") {
    head = Child(root, "channel");
    if (head) {
      entries = Each(*head, "item");
    }
  } else if (kind == "RDF") {
    head = Child(root, "channel");
    entries = Each(root, "item");
  } else if (kind == "feed") {
    atom = true;
    head = &root;
    entries = Each(root, "entry");
  }
  if (!head) {
    return parsed;
  }
  parsed.is_feed = true;
  parsed.title = RssPlainText(TextOf(Child(*head, "title")), kMostTitle);
  parsed.site = atom ? AtomLink(*head, base)
                     : WebLink(TextOf(Child(*head, "link"), kMostLink), base);

  std::set<std::string> seen;
  for (const base::Value* entry : entries) {
    if (parsed.items.size() >= kMostItems) {
      break;
    }
    RssItem item;
    item.title = RssPlainText(TextOf(Child(*entry, "title")), kMostTitle);
    std::string id;
    std::string date;
    std::string body;
    if (atom) {
      item.link = AtomLink(*entry, base);
      id = TextOf(Child(*entry, "id"), kMostId * 2);
      date = TextOf(Child(*entry, "updated"), 80);
      if (date.empty()) {
        date = TextOf(Child(*entry, "published"), 80);
      }
      body = TextOf(Child(*entry, "summary"));
      if (body.empty()) {
        body = TextOf(Child(*entry, "content"));
      }
    } else {
      item.link = WebLink(TextOf(Child(*entry, "link"), kMostLink), base);
      const base::Value* guid = Child(*entry, "guid");
      id = TextOf(guid, kMostId * 2);
      // A guid is the item's address unless the feed says it is not.
      if (item.link.empty() && guid &&
          data_decoder::GetXmlElementAttribute(*guid, "isPermaLink") !=
              "false") {
        item.link = WebLink(id, GURL());
      }
      date = TextOf(Child(*entry, "pubDate"), 80);
      if (date.empty()) {
        date = TextOf(Child(*entry, "dc:date"), 80);
      }
      body = TextOf(Child(*entry, "description"));
      if (body.empty()) {
        body = TextOf(Child(*entry, "content:encoded"));
      }
    }
    item.summary = RssPlainText(body, kMostSummary);
    if (item.title.empty()) {
      item.title = Cut(item.summary, 100);
    }
    if (item.title.empty()) {
      item.title = item.link;
    }
    if (item.title.empty()) {
      continue;  // nothing to show
    }
    id = std::string(base::TrimWhitespaceASCII(id, base::TRIM_ALL));
    if (id.empty()) {
      id = !item.link.empty() ? item.link : item.title;
    }
    item.id = Cut(id, kMostId);
    if (!base::IsStringUTF8AllowingNoncharacters(item.id) ||
        !seen.insert(item.id).second) {
      continue;
    }
    item.date = DateOf(date, now);
    parsed.items.push_back(std::move(item));
  }
  return parsed;
}

namespace {

void OutlinesIn(const base::Value& node,
                int depth,
                std::vector<std::pair<GURL, std::string>>* found) {
  if (depth > kDeepest || found->size() >= kMostFeeds) {
    return;
  }
  const base::ListValue* children = ChildrenOf(node);
  if (!children) {
    return;
  }
  for (const base::Value& child : *children) {
    const std::string* tag = TagOf(child);
    if (!tag) {
      continue;
    }
    if (Local(*tag) == "outline") {
      const GURL url(
          WebLink(data_decoder::GetXmlElementAttribute(child, "xmlUrl"),
                  GURL()));
      if (url.is_valid() && found->size() < kMostFeeds) {
        std::string name = data_decoder::GetXmlElementAttribute(child, "title");
        if (name.empty()) {
          name = data_decoder::GetXmlElementAttribute(child, "text");
        }
        found->emplace_back(url, RssPlainText(name, kMostTitle));
      }
    }
    OutlinesIn(child, depth + 1, found);
  }
}

}  // namespace

std::vector<std::pair<GURL, std::string>> RssFeedsInOpml(
    const base::Value& root) {
  std::vector<std::pair<GURL, std::string>> found;
  const std::string* tag = TagOf(root);
  if (tag && Local(*tag) == "opml") {
    OutlinesIn(root, 0, &found);
  }
  return found;
}

// --- The store --------------------------------------------------------------

struct RssStore::Feed {
  std::string id;
  GURL url;
  std::string title;
  // The person named it: the feed's own title no longer replaces the name.
  bool named = false;
  std::string site;
  double added = 0;
  double checked = 0;
  std::string error;
  // What the site said about its last answer, sent back so that it can say
  // "nothing new" in a few bytes.
  std::string etag;
  std::string modified;
  bool busy = false;
  std::vector<RssItem> items;  // newest first

  // Puts what a fetch found among the items: the ones already here keep
  // their place in "read" and their key; new ones are unread.
  void Take(std::vector<RssItem> found, double now) {
    std::map<std::string, size_t> have;
    for (size_t i = 0; i < items.size(); ++i) {
      have[items[i].id] = i;
    }
    double undated = now;
    for (RssItem& item : found) {
      const auto it = have.find(item.id);
      if (it != have.end()) {
        RssItem& old = items[it->second];
        old.title = std::move(item.title);
        old.link = std::move(item.link);
        old.summary = std::move(item.summary);
        if (item.date > 0) {
          old.date = item.date;
        }
        continue;
      }
      item.key = NewKey();
      if (item.date <= 0) {
        // Without a date: when it was first seen, in the feed's order.
        item.date = undated;
        undated -= 1;
      }
      have[item.id] = items.size();
      items.push_back(std::move(item));
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const RssItem& a, const RssItem& b) {
                       return a.date > b.date;
                     });
    if (items.size() > kMostItems) {
      items.resize(kMostItems);
    }
  }
};

// One asking of one address: the feed, or a page that may name its feed.
class RssStore::Fetch {
 public:
  // `feed_id` empty: this is an add, and `done` hears how it ended.
  Fetch(RssStore* store,
        std::string feed_id,
        GURL url,
        std::string etag,
        std::string modified,
        AddCallback done)
      : feed_id(std::move(feed_id)),
        url(std::move(url)),
        etag(std::move(etag)),
        modified(std::move(modified)),
        done(std::move(done)),
        store_(store) {}

  void Start() { Ask(); }

  // What it was for, and what came of it.
  const std::string feed_id;
  GURL url;  // where the feed turned out to be
  std::string etag;
  std::string modified;
  AddCallback done;
  bool not_modified = false;
  std::string error;  // a sentence for the person; empty: it went well
  RssParsed parsed;

 private:
  void Ask() {
    if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
      return Finish("That is not a web address.");
    }
    if (MastBlocks::Get().IsBlocked(url)) {
      return Finish("That site is blocked.");
    }
    auto request = std::make_unique<network::ResourceRequest>();
    request->url = url;
    request->credentials_mode = network::mojom::CredentialsMode::kOmit;
    // The site is asked itself: its own "nothing new" (below) is what saves
    // the bytes, not a copy kept here.
    request->load_flags = net::LOAD_DISABLE_CACHE;
    request->headers.SetHeader(
        net::HttpRequestHeaders::kAccept,
        "application/rss+xml, application/atom+xml, application/xml;q=0.9, "
        "text/xml;q=0.8, */*;q=0.5");
    if (!etag.empty()) {
      request->headers.SetHeader(net::HttpRequestHeaders::kIfNoneMatch, etag);
    }
    if (!modified.empty()) {
      request->headers.SetHeader(net::HttpRequestHeaders::kIfModifiedSince,
                                 modified);
    }
    loader_ = network::SimpleURLLoader::Create(std::move(request), kAnnotation);
    loader_->SetAllowHttpErrorResults(true);
    loader_->SetTimeoutDuration(kAnswerWithin);
    loader_->SetOnRedirectCallback(
        base::BindRepeating(&Fetch::OnRedirect, base::Unretained(this)));
    loader_->DownloadToString(
        store_->profile_->GetDefaultStoragePartition()
            ->GetURLLoaderFactoryForBrowserProcess()
            .get(),
        base::BindOnce(&Fetch::OnBody, base::Unretained(this)), kLargestFeed);
  }

  // A block holds here too: a feed must not be a way to reach a blocked
  // site, by its own address or by being sent on to it.
  void OnRedirect(const GURL& before,
                  const net::RedirectInfo& info,
                  const network::mojom::URLResponseHead& head,
                  std::vector<std::string>* removed_headers) {
    if (info.new_url.SchemeIsHTTPOrHTTPS() &&
        !MastBlocks::Get().IsBlocked(info.new_url)) {
      return;
    }
    loader_.reset();
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&Fetch::Finish, weak_factory_.GetWeakPtr(),
                                  "That site is blocked."));
  }

  void OnBody(std::optional<std::string> body) {
    const int net_error = loader_->NetError();
    const network::mojom::URLResponseHead* head = loader_->ResponseInfo();
    const int code =
        head && head->headers ? head->headers->response_code() : 0;
    const GURL final_url = loader_->GetFinalURL();
    std::string new_etag;
    std::string new_modified;
    if (head && head->headers) {
      new_etag = head->headers->GetNormalizedHeader("ETag").value_or("");
      new_modified =
          head->headers->GetNormalizedHeader("Last-Modified").value_or("");
    }
    loader_.reset();
    if (code == 304) {
      not_modified = true;
      return Finish(std::string());
    }
    if (!body) {
      return Finish(net_error == net::ERR_INSUFFICIENT_RESOURCES
                        ? "That feed is too big (over 2 MB)."
                        : "Nothing answered at that address.");
    }
    if (code < 200 || code >= 300) {
      return Finish(base::StringPrintf(
          "The site answered with an error (%d).", code));
    }
    if (final_url.is_valid() && final_url.SchemeIsHTTPOrHTTPS()) {
      url = final_url;
    }
    etag = new_etag.size() <= 256 ? new_etag : std::string();
    modified = new_modified.size() <= 64 ? new_modified : std::string();
    body_ = std::move(*body);
    // Parsed in a sandboxed helper process, never here.
    store_->Decoder()->ParseXml(
        body_, XmlParser::WhitespaceBehavior::kIgnore,
        base::BindOnce(&Fetch::OnTree, weak_factory_.GetWeakPtr()));
  }

  void OnTree(base::expected<base::Value, std::string> tree) {
    if (tree.has_value()) {
      parsed = ParseFeedTree(*tree, url, NowMs());
    }
    if (parsed.is_feed) {
      body_.clear();
      return Finish(std::string());
    }
    // Not a feed. When adding, it may be a page that names its feed.
    if (feed_id.empty() && !looked_) {
      looked_ = true;
      const GURL named = RssFeedNamedBy(body_, url);
      body_.clear();
      if (named.is_valid() && named != url) {
        url = named;
        etag.clear();
        modified.clear();
        return Ask();
      }
    }
    Finish(feed_id.empty() ? "No feed was found at that address."
                           : "What the site sends is not a feed any more.");
  }

  // The last thing done here: the store lets go of this.
  void Finish(std::string why) {
    error = std::move(why);
    store_->OnFetched(this);
  }

  const raw_ptr<RssStore> store_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  std::string body_;
  bool looked_ = false;
  base::WeakPtrFactory<Fetch> weak_factory_{this};
};

// static
RssStore* RssStore::For(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) {
    return nullptr;
  }
  auto* store = static_cast<RssStore*>(profile->GetUserData(kStoreKey));
  if (!store) {
    auto made = std::make_unique<RssStore>(profile);
    store = made.get();
    profile->SetUserData(kStoreKey, std::move(made));
  }
  return store;
}

RssStore::RssStore(Profile* profile)
    : profile_(profile),
      file_(profile->GetPath().AppendASCII(std::string(kProductName) +
                                           " Feeds.json")),
      files_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {
  profile_observation_.Observe(profile);
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadStore, file_),
      base::BindOnce(&RssStore::OnRead, weak_factory_.GetWeakPtr()));
}

RssStore::~RssStore() = default;

// The profile is closing: its network and its services go before this does
// (this lives on the profile). Everything that touches them stops here.
void RssStore::OnProfileWillBeDestroyed(Profile* profile) {
  closing_ = true;
  fetches_.clear();
  waiting_.clear();
  decoder_.reset();
  if (save_timer_.IsRunning()) {
    save_timer_.Stop();
    Save();
  }
  weak_factory_.InvalidateWeakPtrs();
  profile_observation_.Reset();
}

void RssStore::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void RssStore::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

RssStore::Feed* RssStore::FeedOf(const std::string& id) {
  for (const auto& feed : feeds_) {
    if (feed->id == id) {
      return feed.get();
    }
  }
  return nullptr;
}

RssStore::Feed* RssStore::FeedAt(const GURL& url) {
  for (const auto& feed : feeds_) {
    if (feed->url == url) {
      return feed.get();
    }
  }
  return nullptr;
}

void RssStore::OnRead(std::string json) {
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!root && !json.empty()) {
    files_->PostTask(FROM_HERE, base::BindOnce(&PutAside, file_));
  }
  const base::ListValue* list = root ? root->FindList("feeds") : nullptr;
  std::set<std::string> ids;
  std::set<std::string> keys;
  if (list) {
    for (const base::Value& value : *list) {
      const base::DictValue* dict = value.GetIfDict();
      if (!dict || feeds_.size() >= kMostFeeds) {
        continue;
      }
      const std::string* id = dict->FindString("id");
      const std::string* address = dict->FindString("url");
      const GURL url(address ? *address : std::string());
      if (!id || id->empty() || id->size() > 32 || !url.is_valid() ||
          !url.SchemeIsHTTPOrHTTPS() || !ids.insert(*id).second) {
        continue;
      }
      auto feed = std::make_unique<Feed>();
      feed->id = *id;
      feed->url = url;
      auto text = [&](const char* key, size_t most) {
        const std::string* found = dict->FindString(key);
        return found ? Cut(*found, most) : std::string();
      };
      feed->title = text("title", kMostTitle);
      feed->named = dict->FindBool("named").value_or(false);
      feed->site = WebLink(text("site", kMostLink), GURL());
      feed->added = dict->FindDouble("added").value_or(0);
      feed->checked = dict->FindDouble("checked").value_or(0);
      feed->error = text("error", 200);
      feed->etag = text("etag", 256);
      feed->modified = text("modified", 64);
      if (const base::ListValue* items = dict->FindList("items")) {
        for (const base::Value& entry : *items) {
          const base::DictValue* from = entry.GetIfDict();
          if (!from || feed->items.size() >= kMostItems) {
            continue;
          }
          auto field = [&](const char* key, size_t most) {
            const std::string* found = from->FindString(key);
            return found ? Cut(*found, most) : std::string();
          };
          RssItem item;
          item.key = field("key", 32);
          item.id = field("id", kMostId);
          item.title = field("title", kMostTitle);
          item.link = WebLink(field("link", kMostLink), GURL());
          item.summary = field("summary", kMostSummary);
          item.date = from->FindDouble("date").value_or(0);
          item.read = from->FindBool("read").value_or(false);
          if (item.key.empty() || item.id.empty() || item.title.empty() ||
              !keys.insert(item.key).second) {
            continue;
          }
          feed->items.push_back(std::move(item));
        }
      }
      feeds_.push_back(std::move(feed));
    }
  }
  loaded_ = true;
  std::vector<base::OnceClosure> asked;
  asked.swap(when_loaded_);
  for (base::OnceClosure& closure : asked) {
    std::move(closure).Run();
  }
  Changed(false);
}

base::DictValue RssStore::State() const {
  base::DictValue state;
  state.Set("loaded", loaded_);
  state.Set("checking", static_cast<int>(waiting_.size() + fetches_.size()));
  base::ListValue feeds;
  struct Row {
    raw_ptr<const Feed> feed;
    raw_ptr<const RssItem> item;
  };
  std::vector<Row> rows;
  for (const auto& feed : feeds_) {
    int unread = 0;
    for (const RssItem& item : feed->items) {
      unread += item.read ? 0 : 1;
      rows.push_back({feed.get(), &item});
    }
    base::DictValue dict;
    dict.Set("id", feed->id);
    dict.Set("title", feed->title.empty() ? std::string(feed->url.host())
                                          : feed->title);
    dict.Set("url", feed->url.spec());
    dict.Set("site", feed->site);
    dict.Set("unread", unread);
    dict.Set("count", static_cast<int>(feed->items.size()));
    dict.Set("checked", feed->checked);
    dict.Set("error", feed->error);
    dict.Set("busy", feed->busy);
    feeds.Append(std::move(dict));
  }
  state.Set("feeds", std::move(feeds));
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    return a.item->date > b.item->date;
  });
  state.Set("more", rows.size() > kMostListed);
  if (rows.size() > kMostListed) {
    rows.resize(kMostListed);
  }
  base::ListValue items;
  for (const Row& row : rows) {
    base::DictValue dict;
    dict.Set("key", row.item->key);
    dict.Set("feed", row.feed->id);
    dict.Set("title", row.item->title);
    dict.Set("link", row.item->link);
    dict.Set("summary", row.item->summary);
    dict.Set("date", row.item->date);
    dict.Set("read", row.item->read);
    items.Append(std::move(dict));
  }
  state.Set("items", std::move(items));
  return state;
}

void RssStore::Add(const GURL& url, AddCallback done) {
  if (closing_) {
    return;
  }
  if (!loaded_) {
    when_loaded_.push_back(base::BindOnce(&RssStore::Add,
                                          weak_factory_.GetWeakPtr(), url,
                                          std::move(done)));
    return;
  }
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() ||
      url.spec().size() > kMostLink) {
    std::move(done).Run(std::string(), "That is not a web address.");
    return;
  }
  if (Feed* there = FeedAt(url)) {
    std::move(done).Run(there->id, std::string());
    return;
  }
  if (feeds_.size() >= kMostFeeds) {
    std::move(done).Run(std::string(), "There are 200 feeds already.");
    return;
  }
  fetches_.push_back(std::make_unique<Fetch>(
      this, std::string(), url, std::string(), std::string(), std::move(done)));
  fetches_.back()->Start();
  Changed(false);
}

void RssStore::Import(const std::string& opml,
                      base::OnceCallback<void(int)> done) {
  if (closing_) {
    return;
  }
  if (!loaded_) {
    when_loaded_.push_back(base::BindOnce(&RssStore::Import,
                                          weak_factory_.GetWeakPtr(), opml,
                                          std::move(done)));
    return;
  }
  if (opml.empty() || opml.size() > kLargestFeed) {
    std::move(done).Run(-1);
    return;
  }
  Decoder()->ParseXml(opml, XmlParser::WhitespaceBehavior::kIgnore,
                      base::BindOnce(&RssStore::OnOpml,
                                     weak_factory_.GetWeakPtr(),
                                     std::move(done)));
}

void RssStore::OnOpml(base::OnceCallback<void(int)> done,
                      base::expected<base::Value, std::string> tree) {
  const std::string* tag = tree.has_value() ? TagOf(*tree) : nullptr;
  if (!tag || Local(*tag) != "opml") {
    std::move(done).Run(-1);
    Next();
    return;
  }
  int added = 0;
  const double now = NowMs();
  for (auto& [url, name] : RssFeedsInOpml(*tree)) {
    if (feeds_.size() >= kMostFeeds) {
      break;
    }
    if (FeedAt(url)) {
      continue;
    }
    auto feed = std::make_unique<Feed>();
    feed->id = NewKey();
    feed->url = url;
    feed->title = name;
    feed->added = now;
    feed->busy = true;
    waiting_.push_back(feed->id);
    feeds_.push_back(std::move(feed));
    ++added;
  }
  std::move(done).Run(added);
  Changed(added > 0);
  Next();
}

void RssStore::Remove(const std::string& feed_id) {
  const size_t gone = std::erase_if(
      feeds_, [&](const auto& feed) { return feed->id == feed_id; });
  if (gone) {
    std::erase(waiting_, feed_id);
    Changed(true);
  }
}

void RssStore::Rename(const std::string& feed_id, const std::string& title) {
  Feed* feed = FeedOf(feed_id);
  const std::string name = Cut(
      base::CollapseWhitespaceASCII(title, /*trim_sequences_with_line_breaks=*/
                                    false),
      kMostTitle);
  if (!feed || name.empty() || !base::IsStringUTF8AllowingNoncharacters(name) ||
      feed->title == name) {
    return;
  }
  feed->title = name;
  feed->named = true;
  Changed(true);
}

void RssStore::Check(const std::string& feed_id, bool even_if_fresh) {
  if (closing_) {
    return;
  }
  if (!loaded_) {
    when_loaded_.push_back(base::BindOnce(&RssStore::Check,
                                          weak_factory_.GetWeakPtr(), feed_id,
                                          even_if_fresh));
    return;
  }
  const double now = NowMs();
  bool any = false;
  for (const auto& feed : feeds_) {
    if ((!feed_id.empty() && feed->id != feed_id) || feed->busy) {
      continue;
    }
    if (!even_if_fresh && now - feed->checked < kFresh.InMillisecondsF()) {
      continue;
    }
    feed->busy = true;
    waiting_.push_back(feed->id);
    any = true;
  }
  if (any) {
    Changed(false);
    Next();
  }
}

void RssStore::Next() {
  if (closing_) {
    return;
  }
  auto asking = [&]() {
    return static_cast<size_t>(
        std::ranges::count_if(fetches_, [](const auto& fetch) {
          return !fetch->feed_id.empty();
        }));
  };
  while (!waiting_.empty() && asking() < kAtOnce) {
    const std::string id = waiting_.front();
    waiting_.erase(waiting_.begin());
    Feed* feed = FeedOf(id);
    if (!feed) {
      continue;
    }
    fetches_.push_back(std::make_unique<Fetch>(
        this, id, feed->url, feed->etag, feed->modified, AddCallback()));
    fetches_.back()->Start();
  }
  if (waiting_.empty() && fetches_.empty() && decoder_) {
    // The helper process is let go a while after the last use, and not from
    // inside one of its own answers.
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(
            [](base::WeakPtr<RssStore> self) {
              if (self && self->waiting_.empty() && self->fetches_.empty()) {
                self->decoder_.reset();
              }
            },
            weak_factory_.GetWeakPtr()),
        kDecoderIdle);
  }
}

void RssStore::OnFetched(Fetch* fetch) {
  // Taken out of the list first: it is freed when this returns.
  std::unique_ptr<Fetch> owned;
  for (auto it = fetches_.begin(); it != fetches_.end(); ++it) {
    if (it->get() == fetch) {
      owned = std::move(*it);
      fetches_.erase(it);
      break;
    }
  }
  if (!owned || closing_) {
    return;
  }
  const double now = NowMs();
  if (owned->feed_id.empty()) {
    // An add.
    if (!owned->error.empty()) {
      std::move(owned->done).Run(std::string(), owned->error);
    } else if (Feed* there = FeedAt(owned->url)) {
      std::move(owned->done).Run(there->id, std::string());
    } else if (feeds_.size() >= kMostFeeds) {
      std::move(owned->done).Run(std::string(), "There are 200 feeds already.");
    } else {
      auto feed = std::make_unique<Feed>();
      feed->id = NewKey();
      feed->url = owned->url;
      feed->title = owned->parsed.title;
      feed->site = owned->parsed.site;
      feed->added = now;
      feed->checked = now;
      feed->etag = owned->etag;
      feed->modified = owned->modified;
      feed->Take(std::move(owned->parsed.items), now);
      const std::string id = feed->id;
      feeds_.push_back(std::move(feed));
      std::move(owned->done).Run(id, std::string());
    }
    Changed(owned->error.empty());
  } else if (Feed* feed = FeedOf(owned->feed_id)) {
    feed->busy = false;
    feed->checked = now;
    feed->error = owned->error;
    if (owned->error.empty() && !owned->not_modified) {
      if (!feed->named && !owned->parsed.title.empty()) {
        feed->title = owned->parsed.title;
      }
      if (!owned->parsed.site.empty()) {
        feed->site = owned->parsed.site;
      }
      feed->etag = owned->etag;
      feed->modified = owned->modified;
      feed->Take(std::move(owned->parsed.items), now);
    }
    Changed(true);
  }
  Next();
}

void RssStore::MarkRead(const std::vector<std::string>& keys, bool read) {
  const std::set<std::string> wanted(keys.begin(), keys.end());
  bool any = false;
  for (const auto& feed : feeds_) {
    for (RssItem& item : feed->items) {
      if (item.read != read && wanted.contains(item.key)) {
        item.read = read;
        any = true;
      }
    }
  }
  if (any) {
    Changed(true);
  }
}

void RssStore::MarkAllRead(const std::string& feed_id) {
  bool any = false;
  for (const auto& feed : feeds_) {
    if (!feed_id.empty() && feed->id != feed_id) {
      continue;
    }
    for (RssItem& item : feed->items) {
      if (!item.read) {
        item.read = true;
        any = true;
      }
    }
  }
  if (any) {
    Changed(true);
  }
}

const RssItem* RssStore::Find(const std::string& key) const {
  for (const auto& feed : feeds_) {
    for (const RssItem& item : feed->items) {
      if (item.key == key) {
        return &item;
      }
    }
  }
  return nullptr;
}

void RssStore::Changed(bool save) {
  if (save && !closing_) {
    save_timer_.Start(FROM_HERE, kSaveAfter,
                      base::BindOnce(&RssStore::Save, base::Unretained(this)));
  }
  for (Observer& observer : observers_) {
    observer.OnFeedsChanged();
  }
}

void RssStore::Save() {
  if (!loaded_) {
    return;
  }
  base::ListValue feeds;
  for (const auto& feed : feeds_) {
    base::DictValue dict;
    dict.Set("id", feed->id);
    dict.Set("url", feed->url.spec());
    dict.Set("title", feed->title);
    dict.Set("named", feed->named);
    dict.Set("site", feed->site);
    dict.Set("added", feed->added);
    dict.Set("checked", feed->checked);
    dict.Set("error", feed->error);
    dict.Set("etag", feed->etag);
    dict.Set("modified", feed->modified);
    base::ListValue items;
    for (const RssItem& item : feed->items) {
      base::DictValue entry;
      entry.Set("key", item.key);
      entry.Set("id", item.id);
      entry.Set("title", item.title);
      entry.Set("link", item.link);
      entry.Set("summary", item.summary);
      entry.Set("date", item.date);
      entry.Set("read", item.read);
      items.Append(std::move(entry));
    }
    dict.Set("items", std::move(items));
    feeds.Append(std::move(dict));
  }
  base::DictValue root;
  root.Set("version", 1);
  root.Set("feeds", std::move(feeds));
  std::optional<std::string> json = base::WriteJson(root);
  if (json) {
    files_->PostTask(FROM_HERE,
                     base::BindOnce(&WriteStore, file_, std::move(*json)));
  }
}

data_decoder::DataDecoder* RssStore::Decoder() {
  if (!decoder_) {
    decoder_ = std::make_unique<data_decoder::DataDecoder>();
  }
  return decoder_.get();
}

}  // namespace mast
