// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_BOOKMARKS_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_BOOKMARKS_HANDLER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "components/bookmarks/browser/base_bookmark_model_observer.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "url/gurl.h"

class BrowserWindowInterface;

namespace mast {

// chrome://deck/bookmarks (resources/bookmarks.html): the bookmarks with
// their folders, tags, and suggestions for where an unsorted one belongs.
//
// The bookmarks are Chromium's own (the star, the bookmarks bar and import
// all write the same ones). A tag is Deck's: kept with the bookmark, in its
// extra info under "deck.tags", so it moves, is removed and is put back with
// it. Suggestions are worked out here from how the person already files
// things (mast_bookmark_suggest.h): no model, nothing sent anywhere.
//
//   bookmarksGet                       -> mastBookmarks({...}), see Send()
//   bookmarksAdd [url, title, folder, [tags]]  -> mastBookmarkAdded(id | "")
//   bookmarksFolder [parent, title]    -> mastBookmarkFolderAdded(id | "")
//   bookmarksEdit [id, title, url]     -> mastBookmarkEdited(bool)
//   bookmarksMove [[ids], folder]
//   bookmarksRemove [[ids]]            -> mastBookmarksRemoved(count)
//   bookmarksPutBack                   what the last bookmarksRemove took
//   bookmarksTag [[ids], [add], [remove]]
//   bookmarksRenameTag [tag, to]       on every bookmark; to "": the tag goes
//   bookmarksSuggest [[ids]]           -> mastBookmarkSuggestions({id: {...}})
//   bookmarksOpen [id]                 in a new tab
//
// Ids are the bookmark model's, as text. Everything the page sends is
// checked here: a folder Chromium owns (the bar, "Other bookmarks") or one
// set by a policy is never renamed, moved or removed, and only http, https
// and file addresses are added or opened from this page.
class MastBookmarksHandler : public content::WebUIMessageHandler,
                             public bookmarks::BaseBookmarkModelObserver {
 public:
  MastBookmarksHandler();
  MastBookmarksHandler(const MastBookmarksHandler&) = delete;
  MastBookmarksHandler& operator=(const MastBookmarksHandler&) = delete;
  ~MastBookmarksHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

  // bookmarks::BaseBookmarkModelObserver:
  void BookmarkModelChanged() override;
  void BookmarkModelBeingDeleted() override;
  void BookmarkMetaInfoChanged(const bookmarks::BookmarkNode* node) override;

 private:
  using Handler = void (MastBookmarksHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  // A bookmark or folder as it was, to put it back.
  struct Kept {
    Kept();
    Kept(Kept&&);
    Kept& operator=(Kept&&);
    ~Kept();

    int64_t parent = 0;
    size_t index = 0;
    bool folder = false;
    std::u16string title;
    GURL url;
    std::string tags;
    base::Time added;
    std::vector<Kept> children;
  };

  BrowserWindowInterface* window();
  // The bookmarks, once they are read from the disk; null before that and
  // where there are none (a guest window).
  bookmarks::BookmarkModel* model();
  // The node the page named, if there is one the page may see.
  const bookmarks::BookmarkNode* Node(const base::Value& id);
  // The same, for a list of ids; nodes that may be changed only.
  std::vector<const bookmarks::BookmarkNode*> Nodes(const base::Value& ids);
  // Whether the page may rename, move or remove `node`.
  bool Editable(const bookmarks::BookmarkNode* node);

  static Kept Keep(const bookmarks::BookmarkNode* node);
  void PutBack(const Kept& kept,
               const bookmarks::BookmarkNode* parent,
               size_t index);

  void Send();

  void HandleGet(const base::ListValue& args);
  void HandleAdd(const base::ListValue& args);
  void HandleFolder(const base::ListValue& args);
  void HandleEdit(const base::ListValue& args);
  void HandleMove(const base::ListValue& args);
  void HandleRemove(const base::ListValue& args);
  void HandlePutBack(const base::ListValue& args);
  void HandleTag(const base::ListValue& args);
  void HandleRenameTag(const base::ListValue& args);
  void HandleSuggest(const base::ListValue& args);
  void HandleOpen(const base::ListValue& args);

  // What the last bookmarksRemove took, top down.
  std::vector<Kept> removed_;
  // One answer for a burst of changes (moving forty bookmarks is forty).
  base::OneShotTimer send_timer_;
  base::ScopedObservation<bookmarks::BookmarkModel,
                          bookmarks::BookmarkModelObserver>
      observation_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_BOOKMARKS_HANDLER_H_
