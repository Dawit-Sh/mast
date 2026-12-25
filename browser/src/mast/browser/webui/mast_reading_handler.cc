// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_reading_handler.h"

#include <string>

#include "base/functional/bind.h"
#include "base/location.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/reading_list/reading_list_model_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/prefs/pref_service.h"
#include "components/reading_list/core/reading_list_entry.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_reading.h"
#include "url/gurl.h"

namespace mast {

namespace {

// An address longer than this is not one a person put on a list.
constexpr size_t kLongestAddress = 4096;

}  // namespace

MastReadingHandler::MastReadingHandler() = default;

MastReadingHandler::~MastReadingHandler() = default;

void MastReadingHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastReadingHandler::RegisterMessages() {
  On("readingGet", &MastReadingHandler::HandleGet);
  On("readingAdd", &MastReadingHandler::HandleAdd);
  On("readingRead", &MastReadingHandler::HandleRead);
  On("readingRemove", &MastReadingHandler::HandleRemove);
  On("readingOpen", &MastReadingHandler::HandleOpen);
  On("readingOpenCopy", &MastReadingHandler::HandleOpenCopy);
  On("readingKeepCopy", &MastReadingHandler::HandleKeepCopy);
  On("readingKeep", &MastReadingHandler::HandleKeep);
}

void MastReadingHandler::OnJavascriptAllowed() {
  Profile* p = profile();
  if (!ReadingAvailable(p)) {
    return;
  }
  StartReading(p);
  if (ReadingListModel* list =
          ReadingListModelFactory::GetForBrowserContext(p)) {
    observation_.Observe(list);
  }
  prefs_.Init(p->GetPrefs());
  const base::RepeatingClosure send =
      base::BindRepeating(&MastReadingHandler::Send, base::Unretained(this));
  prefs_.Add(kReadingCopiesPref, send);
  prefs_.Add(kReadingKeepCopiesPref, send);
}

void MastReadingHandler::OnJavascriptDisallowed() {
  observation_.Reset();
  prefs_.RemoveAll();
}

void MastReadingHandler::ReadingListModelLoaded(const ReadingListModel* model) {
  Send();
}

void MastReadingHandler::ReadingListDidApplyChanges(ReadingListModel* model) {
  Send();
}

void MastReadingHandler::ReadingListModelBeingShutdown(
    const ReadingListModel* model) {
  observation_.Reset();
}

void MastReadingHandler::ReadingListModelBeingDeleted(
    const ReadingListModel* model) {
  observation_.Reset();
}

Profile* MastReadingHandler::profile() {
  return Profile::FromWebUI(web_ui());
}

BrowserWindowInterface* MastReadingHandler::window() {
  tabs::TabInterface* tab =
      tabs::TabInterface::MaybeGetFromContents(web_ui()->GetWebContents());
  return tab ? tab->GetBrowserWindowInterface() : nullptr;
}

ReadingListModel* MastReadingHandler::model() {
  Profile* p = profile();
  ReadingListModel* list =
      ReadingAvailable(p) ? ReadingListModelFactory::GetForBrowserContext(p)
                          : nullptr;
  return list && list->loaded() ? list : nullptr;
}

bool MastReadingHandler::Listed(const base::ListValue& args, GURL* url) {
  if (args.empty() || !args[0].is_string() ||
      args[0].GetString().size() > kLongestAddress) {
    return false;
  }
  const GURL address(args[0].GetString());
  ReadingListModel* list = model();
  if (!list || !address.is_valid() || !list->GetEntryByURL(address)) {
    return false;
  }
  *url = address;
  return true;
}

void MastReadingHandler::Send() {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastReading", ReadingListForPage(profile()));
  }
}

void MastReadingHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  Send();
}

void MastReadingHandler::HandleAdd(const base::ListValue& args) {
  AllowJavascript();
  bool added = false;
  if (!args.empty() && args[0].is_string() &&
      args[0].GetString().size() <= kLongestAddress) {
    const GURL url(args[0].GetString());
    added = url.is_valid() && url.SchemeIsHTTPOrHTTPS() &&
            AddToReadingList(profile(), url, std::string());
  }
  CallJavascriptFunction("mastReadingAdded", base::Value(added));
  Send();
}

void MastReadingHandler::HandleRead(const base::ListValue& args) {
  AllowJavascript();
  GURL url;
  if (Listed(args, &url) && args.size() > 1 && args[1].is_bool()) {
    model()->SetReadStatusIfExists(url, args[1].GetBool());
  }
  Send();
}

void MastReadingHandler::HandleRemove(const base::ListValue& args) {
  AllowJavascript();
  GURL url;
  if (Listed(args, &url)) {
    model()->RemoveEntryByURL(url, FROM_HERE);
  }
  Send();
}

void MastReadingHandler::HandleOpen(const base::ListValue& args) {
  AllowJavascript();
  GURL url;
  BrowserWindowInterface* w = window();
  if (w && Listed(args, &url) && url.SchemeIsHTTPOrHTTPS()) {
    model()->SetReadStatusIfExists(url, true);
    OpenTabInContainer(w, std::string(), url);
  }
}

void MastReadingHandler::HandleOpenCopy(const base::ListValue& args) {
  AllowJavascript();
  GURL url;
  BrowserWindowInterface* w = window();
  if (w && Listed(args, &url)) {
    OpenReadingCopy(w, url);
  }
}

void MastReadingHandler::HandleKeepCopy(const base::ListValue& args) {
  AllowJavascript();
  GURL url;
  BrowserWindowInterface* w = window();
  if (w && Listed(args, &url)) {
    KeepReadingCopy(w, url);
  }
}

void MastReadingHandler::HandleKeep(const base::ListValue& args) {
  AllowJavascript();
  Profile* p = profile();
  if (ReadingAvailable(p) && !args.empty() && args[0].is_bool()) {
    p->GetPrefs()->SetBoolean(kReadingKeepCopiesPref, args[0].GetBool());
  }
  Send();
}

}  // namespace mast
