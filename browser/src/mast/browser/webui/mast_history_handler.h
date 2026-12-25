// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_HISTORY_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_HISTORY_HANDLER_H_

#include "base/memory/weak_ptr.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/values.h"
#include "content/public/browser/web_ui_message_handler.h"

namespace mast {

// chrome://deck/history (resources/history.html): what was visited in a day,
// a week or a month, with the numbers behind it: how many pages and sites,
// when in the day, which sites most, and how each page was reached (a link on
// the same site, a link from another site, typed, searched, a bookmark...).
//
// Everything is read from the history database in ONE task on the history
// thread per view ("historyRange"), which counts there and hands back only
// the totals and one page of rows, so a long history costs the window
// nothing. Nothing is kept or sent anywhere: the numbers are worked out from
// what Chromium already stores.
//
//   historyRange  [{from, to, aroundFrom, aroundTo, text, site, how, offset,
//                   count, number}] (times in ms since 1970)
//                 -> mastHistory(number, {...})
//   historyForget [url]        every visit to that page
//   historyForgetRange [from, to]
//                 -> mastHistoryChanged() when it is done
class MastHistoryHandler : public content::WebUIMessageHandler {
 public:
  MastHistoryHandler();
  MastHistoryHandler(const MastHistoryHandler&) = delete;
  MastHistoryHandler& operator=(const MastHistoryHandler&) = delete;
  ~MastHistoryHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptDisallowed() override;

 private:
  using Handler = void (MastHistoryHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  void HandleRange(const base::ListValue& args);
  void HandleForget(const base::ListValue& args);
  void HandleForgetRange(const base::ListValue& args);

  void OnRange(int number, base::DictValue found);
  void OnForgotten();

  // Questions and deletes apart: a newer question drops the older one, and
  // must never drop a delete.
  base::CancelableTaskTracker questions_;
  base::CancelableTaskTracker deletes_;
  base::WeakPtrFactory<MastHistoryHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_HISTORY_HANDLER_H_
