// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_READING_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_READING_HANDLER_H_

#include "base/scoped_observation.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/reading_list/core/reading_list_model.h"
#include "components/reading_list/core/reading_list_model_observer.h"
#include "content/public/browser/web_ui_message_handler.h"

class BrowserWindowInterface;
class GURL;
class Profile;

namespace mast {

// chrome://deck/reading (resources/reading.html): the reading list, each
// page with the copy kept of it (mast/browser/ui/mast_reading.h).
//
//   readingGet                 -> mastReading({...}), see ReadingListForPage
//   readingAdd [url]           adds a link (http or https)
//   readingRead [url, read]    marks it read or unread
//   readingRemove [url]        takes it off the list, its copy with it
//   readingOpen [url]          opens the page in a new tab and marks it read
//   readingOpenCopy [url]      opens the copy kept of it
//   readingKeepCopy [url]      takes the copy (again)
//   readingKeep [on]           whether copies are taken when a page is added
//
// The page is told again (mastReading) whenever the list or a copy changes.
// Addresses come from the page as text and are checked here: only entries
// that are on the list are opened, changed or copied.
class MastReadingHandler : public content::WebUIMessageHandler,
                           public ReadingListModelObserver {
 public:
  MastReadingHandler();
  MastReadingHandler(const MastReadingHandler&) = delete;
  MastReadingHandler& operator=(const MastReadingHandler&) = delete;
  ~MastReadingHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

  // ReadingListModelObserver:
  void ReadingListModelLoaded(const ReadingListModel* model) override;
  void ReadingListDidApplyChanges(ReadingListModel* model) override;
  void ReadingListModelBeingShutdown(const ReadingListModel* model) override;
  void ReadingListModelBeingDeleted(const ReadingListModel* model) override;

 private:
  using Handler = void (MastReadingHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  Profile* profile();
  BrowserWindowInterface* window();
  // The list, if it can be used now; null in a private window.
  ReadingListModel* model();
  // The entry's address, if `args[0]` names one that is on the list.
  bool Listed(const base::ListValue& args, GURL* url);
  void Send();

  void HandleGet(const base::ListValue& args);
  void HandleAdd(const base::ListValue& args);
  void HandleRead(const base::ListValue& args);
  void HandleRemove(const base::ListValue& args);
  void HandleOpen(const base::ListValue& args);
  void HandleOpenCopy(const base::ListValue& args);
  void HandleKeepCopy(const base::ListValue& args);
  void HandleKeep(const base::ListValue& args);

  PrefChangeRegistrar prefs_;
  base::ScopedObservation<ReadingListModel, ReadingListModelObserver>
      observation_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_READING_HANDLER_H_
