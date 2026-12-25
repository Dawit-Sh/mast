// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_bookmarks_handler.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/bookmarks/browser/bookmark_client.h"
#include "components/bookmarks/browser/bookmark_node.h"
#include "components/bookmarks/browser/bookmark_utils.h"
#include "components/bookmarks/common/bookmark_metrics.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/webui/mast_bookmark_suggest.h"

namespace mast {

namespace {

using bookmarks::BookmarkModel;
using bookmarks::BookmarkNode;
using bookmarks::metrics::BookmarkEditSource;

// Where a bookmark's tags are kept: in its extra info, a comma between them.
constexpr char kTagsKey[] = "deck.tags";

// In bytes.
constexpr size_t kLongestAddress = 4096;
constexpr size_t kLongestTitle = 400;
constexpr size_t kLongestTag = 32;
constexpr size_t kMostTags = 12;
// In one message, and on the page.
constexpr size_t kMostAtOnce = 2000;
constexpr size_t kMostListed = 20000;

std::string Id(const BookmarkNode* node) {
  return base::NumberToString(node->id());
}

std::vector<std::string> TagsOf(const BookmarkNode* node) {
  std::string value;
  if (!node->GetMetaInfo(kTagsKey, &value)) {
    return {};
  }
  return base::SplitString(value, ",", base::TRIM_WHITESPACE,
                           base::SPLIT_WANT_NONEMPTY);
}

void SetTags(BookmarkModel* model,
             const BookmarkNode* node,
             const std::vector<std::string>& tags) {
  if (tags.empty()) {
    model->DeleteNodeMetaInfo(node, kTagsKey);
  } else {
    model->SetNodeMetaInfo(node, kTagsKey, base::JoinString(tags, ","));
  }
}

// A tag as it is kept: lower case, one space between its words, no comma.
// Empty if `text` is not a tag.
std::string CleanTag(std::string_view text) {
  if (text.size() > 4 * kLongestTag || !base::IsStringUTF8(text)) {
    return std::string();
  }
  std::string tag;
  base::RemoveChars(text, ",", &tag);
  tag = base::ToLowerASCII(base::CollapseWhitespaceASCII(tag, false));
  std::erase_if(tag, [](char c) {
    return static_cast<unsigned char>(c) < 0x20 || c == 0x7f;
  });
  if (tag.size() > kLongestTag) {
    std::string cut;
    base::TruncateUTF8ToByteSize(tag, kLongestTag, &cut);
    tag = base::CollapseWhitespaceASCII(cut, false);
  }
  return tag;
}

std::vector<std::string> CleanTags(const base::Value& list) {
  std::vector<std::string> tags;
  if (!list.is_list()) {
    return tags;
  }
  for (const base::Value& value : list.GetList()) {
    if (!value.is_string() || tags.size() >= kMostTags) {
      continue;
    }
    std::string tag = CleanTag(value.GetString());
    if (!tag.empty() && !std::ranges::contains(tags, tag)) {
      tags.push_back(std::move(tag));
    }
  }
  return tags;
}

// A title as it is kept, or empty if `value` is not one.
std::u16string CleanTitle(const base::Value& value) {
  if (!value.is_string() || value.GetString().size() > kLongestTitle ||
      !base::IsStringUTF8(value.GetString())) {
    return std::u16string();
  }
  return base::UTF8ToUTF16(
      base::CollapseWhitespaceASCII(value.GetString(), false));
}

// An address this page may add or open.
bool Allowed(const GURL& url) {
  return url.is_valid() && url.spec().size() <= kLongestAddress &&
         (url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile());
}

// The folders at the top (the bookmarks bar, "Other bookmarks", and the
// mobile one when it has something), without those a policy set.
std::vector<const BookmarkNode*> Tops(BookmarkModel* model) {
  std::vector<const BookmarkNode*> tops;
  for (const auto& node : model->root_node()->children()) {
    if (node->is_folder() && node->IsVisible() &&
        !model->client()->IsNodeManaged(node.get())) {
      tops.push_back(node.get());
    }
  }
  return tops;
}

// Every folder and bookmark under `folder`, itself first.
void Under(const BookmarkNode* folder, std::vector<const BookmarkNode*>* out) {
  out->push_back(folder);
  for (const auto& child : folder->children()) {
    if (child->is_folder()) {
      Under(child.get(), out);
    } else {
      out->push_back(child.get());
    }
  }
}

std::vector<const BookmarkNode*> Everything(BookmarkModel* model) {
  std::vector<const BookmarkNode*> all;
  for (const BookmarkNode* top : Tops(model)) {
    Under(top, &all);
  }
  return all;
}

// "bar", "other", "mobile" for the folders Chromium owns; "" for the rest.
std::string TopKind(BookmarkModel* model, const BookmarkNode* folder) {
  if (folder == model->bookmark_bar_node() ||
      folder == model->account_bookmark_bar_node()) {
    return "bar";
  }
  if (folder == model->mobile_node() ||
      folder == model->account_mobile_node()) {
    return "mobile";
  }
  return model->is_permanent_node(folder) ? "other" : "";
}

// The folder, then its bookmarks, then its folders, for the page.
void ListFolder(BookmarkModel* model,
                const BookmarkNode* folder,
                int depth,
                base::ListValue* folders,
                base::ListValue* items,
                std::map<std::string, int>* tags,
                bool* more) {
  int count = 0;
  for (const auto& child : folder->children()) {
    count += child->is_url() ? 1 : 0;
  }
  folders->Append(
      base::DictValue()
          .Set("id", Id(folder))
          .Set("title", base::UTF16ToUTF8(folder->GetTitle()))
          .Set("parent", depth ? Id(folder->parent()) : std::string())
          .Set("depth", depth)
          .Set("count", count)
          .Set("top", TopKind(model, folder)));
  for (const auto& child : folder->children()) {
    if (!child->is_url()) {
      continue;
    }
    if (items->size() >= kMostListed) {
      *more = true;
      break;
    }
    base::ListValue own;
    for (std::string& tag : TagsOf(child.get())) {
      ++(*tags)[tag];
      own.Append(std::move(tag));
    }
    items->Append(
        base::DictValue()
            .Set("id", Id(child.get()))
            .Set("title", base::UTF16ToUTF8(child->GetTitle()))
            .Set("url", child->url().spec())
            .Set("site", BookmarkHost(child->url()))
            .Set("folder", Id(folder))
            .Set("added",
                 static_cast<double>(
                     child->date_added().InMillisecondsSinceUnixEpoch()))
            .Set("opens", Allowed(child->url()))
            .Set("tags", std::move(own)));
  }
  for (const auto& child : folder->children()) {
    if (child->is_folder()) {
      ListFolder(model, child.get(), depth + 1, folders, items, tags, more);
    }
  }
}

BookmarkFacts FactsOf(BookmarkModel* model, const BookmarkNode* node) {
  BookmarkFacts facts;
  facts.id = node->id();
  facts.host = BookmarkHost(node->url());
  facts.words =
      BookmarkWords(base::UTF16ToUTF8(node->GetTitle()), node->url());
  facts.folder = node->parent()->id();
  facts.filed = !model->is_permanent_node(node->parent());
  facts.tags = TagsOf(node);
  return facts;
}

}  // namespace

MastBookmarksHandler::Kept::Kept() = default;
MastBookmarksHandler::Kept::Kept(Kept&&) = default;
MastBookmarksHandler::Kept& MastBookmarksHandler::Kept::operator=(Kept&&) =
    default;
MastBookmarksHandler::Kept::~Kept() = default;

MastBookmarksHandler::MastBookmarksHandler() = default;

MastBookmarksHandler::~MastBookmarksHandler() = default;

void MastBookmarksHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastBookmarksHandler::RegisterMessages() {
  On("bookmarksGet", &MastBookmarksHandler::HandleGet);
  On("bookmarksAdd", &MastBookmarksHandler::HandleAdd);
  On("bookmarksFolder", &MastBookmarksHandler::HandleFolder);
  On("bookmarksEdit", &MastBookmarksHandler::HandleEdit);
  On("bookmarksMove", &MastBookmarksHandler::HandleMove);
  On("bookmarksRemove", &MastBookmarksHandler::HandleRemove);
  On("bookmarksPutBack", &MastBookmarksHandler::HandlePutBack);
  On("bookmarksTag", &MastBookmarksHandler::HandleTag);
  On("bookmarksRenameTag", &MastBookmarksHandler::HandleRenameTag);
  On("bookmarksSuggest", &MastBookmarksHandler::HandleSuggest);
  On("bookmarksOpen", &MastBookmarksHandler::HandleOpen);
}

void MastBookmarksHandler::OnJavascriptAllowed() {
  if (BookmarkModel* all = BookmarkModelFactory::GetForBrowserContext(
          Profile::FromWebUI(web_ui()))) {
    observation_.Observe(all);
  }
}

void MastBookmarksHandler::OnJavascriptDisallowed() {
  observation_.Reset();
  send_timer_.Stop();
}

void MastBookmarksHandler::BookmarkModelChanged() {
  if (!send_timer_.IsRunning()) {
    send_timer_.Start(FROM_HERE, base::Milliseconds(120),
                      base::BindOnce(&MastBookmarksHandler::Send,
                                     base::Unretained(this)));
  }
}

void MastBookmarksHandler::BookmarkModelBeingDeleted() {
  observation_.Reset();
  send_timer_.Stop();
}

void MastBookmarksHandler::BookmarkMetaInfoChanged(const BookmarkNode* node) {
  BookmarkModelChanged();
}

BrowserWindowInterface* MastBookmarksHandler::window() {
  tabs::TabInterface* tab =
      tabs::TabInterface::MaybeGetFromContents(web_ui()->GetWebContents());
  return tab ? tab->GetBrowserWindowInterface() : nullptr;
}

BookmarkModel* MastBookmarksHandler::model() {
  BookmarkModel* all = BookmarkModelFactory::GetForBrowserContext(
      Profile::FromWebUI(web_ui()));
  return all && all->loaded() ? all : nullptr;
}

const BookmarkNode* MastBookmarksHandler::Node(const base::Value& id) {
  BookmarkModel* all = model();
  int64_t number = 0;
  if (!all || !id.is_string() ||
      !base::StringToInt64(id.GetString(), &number)) {
    return nullptr;
  }
  const BookmarkNode* node = bookmarks::GetBookmarkNodeByID(all, number);
  if (!node || all->is_root_node(node) || !node->IsVisible() ||
      all->client()->IsNodeManaged(node)) {
    return nullptr;
  }
  return node;
}

std::vector<const BookmarkNode*> MastBookmarksHandler::Nodes(
    const base::Value& ids) {
  std::vector<const BookmarkNode*> nodes;
  if (!ids.is_list() || ids.GetList().size() > kMostAtOnce) {
    return nodes;
  }
  for (const base::Value& id : ids.GetList()) {
    const BookmarkNode* node = Node(id);
    if (node && Editable(node) && !std::ranges::contains(nodes, node)) {
      nodes.push_back(node);
    }
  }
  return nodes;
}

bool MastBookmarksHandler::Editable(const BookmarkNode* node) {
  BookmarkModel* all = model();
  return all && node && !all->is_permanent_node(node);
}

// static
MastBookmarksHandler::Kept MastBookmarksHandler::Keep(
    const BookmarkNode* node) {
  Kept kept;
  kept.parent = node->parent()->id();
  kept.index = node->parent()->GetIndexOf(node).value_or(0);
  kept.folder = node->is_folder();
  kept.title = node->GetTitle();
  kept.url = node->url();
  node->GetMetaInfo(kTagsKey, &kept.tags);
  kept.added = node->date_added();
  for (const auto& child : node->children()) {
    kept.children.push_back(Keep(child.get()));
  }
  return kept;
}

void MastBookmarksHandler::PutBack(const Kept& kept,
                                   const BookmarkNode* parent,
                                   size_t index) {
  BookmarkModel* all = model();
  if (!all || !parent) {
    return;
  }
  BookmarkNode::MetaInfoMap info;
  if (!kept.tags.empty()) {
    info[kTagsKey] = kept.tags;
  }
  const BookmarkNode::MetaInfoMap* extra = info.empty() ? nullptr : &info;
  if (kept.folder) {
    const BookmarkNode* folder =
        all->AddFolder(parent, index, kept.title, extra, kept.added);
    for (size_t i = 0; folder && i < kept.children.size(); ++i) {
      PutBack(kept.children[i], folder, i);
    }
  } else if (kept.url.is_valid()) {
    all->AddURL(parent, index, kept.title, kept.url, extra, kept.added);
  }
}

// What the page gets:
//   none: no bookmarks in this window at all (a guest window).
//   loaded: false until they are read from the disk.
//   folders: [{id, title, parent, depth, count, top}], a folder before what
//     is in it. `count`: the bookmarks directly in it. `top`: "bar", "other"
//     or "mobile" for the folders Chromium owns.
//   items: [{id, title, url, site, folder, added, opens, tags: [...]}].
//   tags: [{name, count}], the most used first.
//   more: there are more bookmarks than the page is given.
//   canPutBack: something was removed and can be put back.
void MastBookmarksHandler::Send() {
  if (!IsJavascriptAllowed()) {
    return;
  }
  BookmarkModel* all = model();
  base::ListValue folders;
  base::ListValue items;
  std::map<std::string, int> counts;
  bool more = false;
  if (all) {
    for (const BookmarkNode* top : Tops(all)) {
      ListFolder(all, top, 0, &folders, &items, &counts, &more);
    }
  }
  std::vector<std::pair<int, std::string>> by_use;
  for (const auto& [tag, count] : counts) {
    by_use.emplace_back(count, tag);
  }
  std::stable_sort(by_use.begin(), by_use.end(),
                   [](const auto& a, const auto& b) {
                     return a.first > b.first;
                   });
  base::ListValue tags;
  for (const auto& [count, tag] : by_use) {
    tags.Append(base::DictValue().Set("name", tag).Set("count", count));
  }
  base::DictValue state;
  state.Set("none", !BookmarkModelFactory::GetForBrowserContext(
                        Profile::FromWebUI(web_ui())));
  state.Set("loaded", !!all);
  state.Set("folders", std::move(folders));
  state.Set("items", std::move(items));
  state.Set("tags", std::move(tags));
  state.Set("more", more);
  state.Set("canPutBack", !removed_.empty());
  CallJavascriptFunction("mastBookmarks", state);
}

void MastBookmarksHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  Send();
}

void MastBookmarksHandler::HandleAdd(const base::ListValue& args) {
  AllowJavascript();
  std::string id;
  BookmarkModel* all = model();
  if (all && args.size() >= 3 && args[0].is_string() &&
      args[0].GetString().size() <= kLongestAddress) {
    const GURL url(args[0].GetString());
    const BookmarkNode* parent = Node(args[2]);
    if (!parent || !parent->is_folder()) {
      parent = all->other_node();
    }
    if (Allowed(url)) {
      std::u16string title = CleanTitle(args[1]);
      if (title.empty()) {
        title = base::UTF8ToUTF16(url.has_host() ? std::string(url.host())
                                                 : url.spec());
      }
      BookmarkNode::MetaInfoMap info;
      if (args.size() > 3) {
        const std::vector<std::string> tags = CleanTags(args[3]);
        if (!tags.empty()) {
          info[kTagsKey] = base::JoinString(tags, ",");
        }
      }
      const BookmarkNode* node =
          all->AddURL(parent, parent->children().size(), title, url,
                      info.empty() ? nullptr : &info, std::nullopt,
                      std::nullopt, true);
      if (node) {
        id = Id(node);
      }
    }
  }
  CallJavascriptFunction("mastBookmarkAdded", base::Value(id));
}

void MastBookmarksHandler::HandleFolder(const base::ListValue& args) {
  AllowJavascript();
  std::string id;
  BookmarkModel* all = model();
  if (all && args.size() >= 2) {
    const BookmarkNode* parent = Node(args[0]);
    if (!parent || !parent->is_folder()) {
      parent = all->other_node();
    }
    const std::u16string title = CleanTitle(args[1]);
    if (!title.empty()) {
      if (const BookmarkNode* folder =
              all->AddFolder(parent, parent->children().size(), title)) {
        id = Id(folder);
      }
    }
  }
  CallJavascriptFunction("mastBookmarkFolderAdded", base::Value(id));
}

void MastBookmarksHandler::HandleEdit(const base::ListValue& args) {
  AllowJavascript();
  bool done = false;
  BookmarkModel* all = model();
  const BookmarkNode* node = args.size() >= 2 ? Node(args[0]) : nullptr;
  if (all && node && Editable(node)) {
    const std::u16string title = CleanTitle(args[1]);
    GURL url;
    bool address_ok = true;
    if (node->is_url() && args.size() > 2 && args[2].is_string() &&
        !args[2].GetString().empty() &&
        args[2].GetString().size() <= kLongestAddress) {
      url = GURL(args[2].GetString());
      if (url == node->url()) {
        url = GURL();
      } else {
        address_ok = Allowed(url);
      }
    }
    if (!title.empty() && address_ok) {
      if (title != node->GetTitle()) {
        all->SetTitle(node, title, BookmarkEditSource::kUser);
      }
      if (url.is_valid()) {
        all->SetURL(node, url, BookmarkEditSource::kUser);
      }
      done = true;
    }
  }
  CallJavascriptFunction("mastBookmarkEdited", base::Value(done));
}

void MastBookmarksHandler::HandleMove(const base::ListValue& args) {
  AllowJavascript();
  BookmarkModel* all = model();
  const BookmarkNode* target = args.size() >= 2 ? Node(args[1]) : nullptr;
  if (!all || !target || !target->is_folder()) {
    return;
  }
  for (const BookmarkNode* node : Nodes(args[0])) {
    // Not into itself, and not to where it is.
    if (node == target || node->parent() == target ||
        bookmarks::IsDescendantOf(target, node)) {
      continue;
    }
    all->Move(node, target, target->children().size());
  }
}

void MastBookmarksHandler::HandleRemove(const base::ListValue& args) {
  AllowJavascript();
  int count = 0;
  BookmarkModel* all = model();
  if (all && !args.empty()) {
    const std::vector<const BookmarkNode*> named = Nodes(args[0]);
    // What is in a folder that goes too goes with the folder.
    std::vector<const BookmarkNode*> going;
    for (const BookmarkNode* node : named) {
      const bool inside = std::ranges::any_of(
          named, [&](const BookmarkNode* other) {
            return other != node && other->is_folder() &&
                   bookmarks::IsDescendantOf(node, other);
          });
      if (!inside) {
        going.push_back(node);
      }
    }
    std::vector<Kept> kept;
    for (const BookmarkNode* node : going) {
      kept.push_back(Keep(node));
    }
    // In the order they stood, so each goes back to its own place.
    std::sort(kept.begin(), kept.end(), [](const Kept& a, const Kept& b) {
      return std::tie(a.parent, a.index) < std::tie(b.parent, b.index);
    });
    for (const BookmarkNode* node : going) {
      all->Remove(node, BookmarkEditSource::kUser, FROM_HERE);
      ++count;
    }
    if (count) {
      removed_ = std::move(kept);
    }
  }
  CallJavascriptFunction("mastBookmarksRemoved", base::Value(count));
}

void MastBookmarksHandler::HandlePutBack(const base::ListValue& args) {
  AllowJavascript();
  BookmarkModel* all = model();
  if (!all) {
    return;
  }
  std::vector<Kept> kept = std::move(removed_);
  removed_.clear();
  for (const Kept& one : kept) {
    const BookmarkNode* parent =
        bookmarks::GetBookmarkNodeByID(all, one.parent);
    // Its folder may be gone since.
    if (!parent || !parent->is_folder() || all->is_root_node(parent) ||
        all->client()->IsNodeManaged(parent)) {
      parent = all->other_node();
    }
    PutBack(one, parent, std::min(one.index, parent->children().size()));
  }
  BookmarkModelChanged();
}

void MastBookmarksHandler::HandleTag(const base::ListValue& args) {
  AllowJavascript();
  BookmarkModel* all = model();
  if (!all || args.size() < 3) {
    return;
  }
  const std::vector<std::string> add = CleanTags(args[1]);
  const std::vector<std::string> remove = CleanTags(args[2]);
  for (const BookmarkNode* node : Nodes(args[0])) {
    if (!node->is_url()) {
      continue;
    }
    const std::vector<std::string> before = TagsOf(node);
    std::vector<std::string> tags = before;
    std::erase_if(tags, [&](const std::string& tag) {
      return std::ranges::contains(remove, tag);
    });
    for (const std::string& tag : add) {
      if (tags.size() < kMostTags && !std::ranges::contains(tags, tag)) {
        tags.push_back(tag);
      }
    }
    if (tags != before) {
      SetTags(all, node, tags);
    }
  }
}

void MastBookmarksHandler::HandleRenameTag(const base::ListValue& args) {
  AllowJavascript();
  BookmarkModel* all = model();
  if (!all || args.size() < 2 || !args[0].is_string() ||
      !args[1].is_string()) {
    return;
  }
  const std::string from = CleanTag(args[0].GetString());
  const std::string to = CleanTag(args[1].GetString());
  if (from.empty() || from == to) {
    return;
  }
  for (const BookmarkNode* node : Everything(all)) {
    if (!node->is_url()) {
      continue;
    }
    std::vector<std::string> tags = TagsOf(node);
    const auto at = std::ranges::find(tags, from);
    if (at == tags.end()) {
      continue;
    }
    if (to.empty() || std::ranges::contains(tags, to)) {
      tags.erase(at);
    } else {
      *at = to;
    }
    SetTags(all, node, tags);
  }
}

// Answers {id: {folder, folderTitle, folderWhy, tags: [{name, why}]}} for
// the bookmarks there is something to suggest for.
void MastBookmarksHandler::HandleSuggest(const base::ListValue& args) {
  AllowJavascript();
  base::DictValue out;
  BookmarkModel* all = model();
  if (all && !args.empty()) {
    BookmarkSuggester suggester;
    for (const BookmarkNode* node : Everything(all)) {
      if (node->is_url()) {
        suggester.Add(FactsOf(all, node));
      } else if (!all->is_permanent_node(node)) {
        suggester.AddFolder(node->id(), base::UTF16ToUTF8(node->GetTitle()));
      }
    }
    for (const BookmarkNode* node : Nodes(args[0])) {
      if (!node->is_url()) {
        continue;
      }
      const BookmarkSuggestion suggestion =
          suggester.For(FactsOf(all, node));
      const BookmarkNode* folder =
          suggestion.folder
              ? bookmarks::GetBookmarkNodeByID(all, suggestion.folder)
              : nullptr;
      if (!folder && suggestion.tags.empty()) {
        continue;
      }
      base::DictValue one;
      if (folder) {
        one.Set("folder", Id(folder));
        one.Set("folderTitle", base::UTF16ToUTF8(folder->GetTitle()));
        one.Set("folderWhy", suggestion.folder_why);
      }
      base::ListValue tags;
      for (const auto& [tag, why] : suggestion.tags) {
        tags.Append(base::DictValue().Set("name", tag).Set("why", why));
      }
      one.Set("tags", std::move(tags));
      out.Set(Id(node), std::move(one));
    }
  }
  CallJavascriptFunction("mastBookmarkSuggestions", out);
}

void MastBookmarksHandler::HandleOpen(const base::ListValue& args) {
  AllowJavascript();
  const BookmarkNode* node = args.empty() ? nullptr : Node(args[0]);
  BrowserWindowInterface* w = window();
  if (w && node && node->is_url() && Allowed(node->url())) {
    OpenTabInContainer(w, std::string(), node->url());
  }
}

}  // namespace mast
