// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_history_handler.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "components/history/core/browser/history_database.h"
#include "components/history/core/browser/history_db_task.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_types.h"
#include "components/history/core/browser/url_row.h"
#include "components/keyed_service/core/service_access_type.h"
#include "content/public/browser/web_ui.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace mast {

namespace {

// The most visits one view reads. A month of heavy use is about ten thousand;
// past this the view says that it shows the newest ones only.
constexpr int kMostVisits = 40000;
// The most rows handed to the page at a time, and the most sites listed.
constexpr int kMostRows = 200;
constexpr size_t kMostSites = 12;
// A page left open is not a page being read: one visit counts for at most
// this long in "time spent".
constexpr base::TimeDelta kLongestVisit = base::Minutes(30);

struct Ask {
  base::Time from;
  base::Time to;
  // The stretch the calendar shows (the month around the view).
  base::Time around_from;
  base::Time around_to;
  std::string text;
  std::string site;
  std::string how;
  int offset = 0;
  int count = kMostRows;
};

double Ms(base::Time time) {
  return static_cast<double>(time.InMillisecondsSinceUnixEpoch());
}

// The site of an address as the page shows it: the host without "www.".
std::string SiteOf(const GURL& url) {
  std::string host(url.host());
  if (base::StartsWith(host, "www.")) {
    host.erase(0, 4);
  }
  return host;
}

// How a page was reached, in one word the page turns into a sentence. A link
// is split in two by where it was: "link" on the same site, "referral" from
// another one (`from_site`; empty when the page before is not known).
const char* HowOf(ui::PageTransition transition,
                  const std::string& site,
                  const std::string& from_site) {
  if (ui::PageTransitionGetQualifier(transition) &
      ui::PAGE_TRANSITION_FORWARD_BACK) {
    return "back";
  }
  auto is = [&](ui::PageTransition type) {
    return ui::PageTransitionCoreTypeIs(transition, type);
  };
  if (is(ui::PAGE_TRANSITION_TYPED)) {
    return "typed";
  }
  if (is(ui::PAGE_TRANSITION_AUTO_BOOKMARK)) {
    return "bookmark";
  }
  if (is(ui::PAGE_TRANSITION_GENERATED) || is(ui::PAGE_TRANSITION_KEYWORD) ||
      is(ui::PAGE_TRANSITION_KEYWORD_GENERATED)) {
    return "search";
  }
  if (is(ui::PAGE_TRANSITION_FORM_SUBMIT)) {
    return "form";
  }
  if (is(ui::PAGE_TRANSITION_RELOAD)) {
    return "reload";
  }
  if (is(ui::PAGE_TRANSITION_AUTO_TOPLEVEL)) {
    return "opened";
  }
  return !from_site.empty() && from_site != site ? "referral" : "link";
}

// Reads the visits of the asked stretch and counts them, on the history
// thread; the answer goes back to the UI thread as one value.
class RangeTask : public history::HistoryDBTask {
 public:
  RangeTask(Ask ask, base::OnceCallback<void(base::DictValue)> done)
      : ask_(std::move(ask)), done_(std::move(done)) {}
  ~RangeTask() override = default;

  bool RunOnDBThread(history::HistoryBackend* backend,
                     history::HistoryDatabase* db) override {
    history::QueryOptions options;
    options.begin_time = std::min(ask_.around_from, ask_.from);
    options.end_time = std::max(ask_.around_to, ask_.to);
    options.duplicate_policy = history::QueryOptions::KEEP_ALL_DUPLICATES;
    options.max_count = kMostVisits;
    history::VisitVector visits;
    db->GetVisibleVisitsInRange(options, &visits);
    found_.Set("capped", static_cast<int>(visits.size()) >= kMostVisits);

    // The pages behind the visits, read once each.
    struct Page {
      GURL url;
      std::string title;
      std::string site;
      bool hidden = true;
    };
    std::map<history::URLID, Page> pages;
    auto page_of = [&](history::URLID id) -> const Page& {
      auto it = pages.find(id);
      if (it != pages.end()) {
        return it->second;
      }
      Page page;
      history::URLRow row;
      if (db->GetURLRow(id, &row)) {
        page.url = row.url();
        page.title = base::UTF16ToUTF8(row.title());
        page.site = SiteOf(row.url());
        page.hidden = row.hidden();
      }
      return pages.emplace(id, std::move(page)).first->second;
    };
    // Which page a visit was on, for "where it came from". The visits just
    // read are known; one from before the stretch is looked up.
    std::map<history::VisitID, history::URLID> page_of_visit;
    for (const history::VisitRow& visit : visits) {
      page_of_visit[visit.visit_id] = visit.url_id;
    }
    auto came_from = [&](const history::VisitRow& visit) -> const Page* {
      const history::VisitID before =
          visit.referring_visit ? visit.referring_visit : visit.opener_visit;
      if (!before) {
        return nullptr;
      }
      auto it = page_of_visit.find(before);
      if (it == page_of_visit.end()) {
        history::VisitRow row;
        if (!db->GetRowForVisit(before, &row)) {
          return nullptr;
        }
        it = page_of_visit.emplace(before, row.url_id).first;
      }
      const Page& page = page_of(it->second);
      return page.url.is_valid() ? &page : nullptr;
    };

    // The calendar: visits a day, over the stretch around the view.
    std::map<double, int> days;
    // The view itself.
    int total = 0;
    base::TimeDelta spent;
    int hours[24] = {};
    std::set<history::URLID> distinct_pages;
    struct Site {
      int visits = 0;
      base::TimeDelta spent;
    };
    std::map<std::string, Site> sites;
    std::map<std::string, int> hows;
    struct Row {
      const history::VisitRow* visit;
      const Page* page;
      const Page* from;
      const char* how;
    };
    std::vector<Row> rows;
    const std::string text = base::ToLowerASCII(ask_.text);

    for (const history::VisitRow& visit : visits) {
      const Page& page = page_of(visit.url_id);
      if (page.hidden || !page.url.is_valid()) {
        continue;
      }
      if (visit.visit_time >= ask_.around_from &&
          visit.visit_time < ask_.around_to) {
        ++days[Ms(visit.visit_time.LocalMidnight())];
      }
      if (visit.visit_time < ask_.from || visit.visit_time >= ask_.to) {
        continue;
      }
      const Page* from = came_from(visit);
      std::string from_site = from ? from->site : std::string();
      if (!from && visit.external_referrer_url.is_valid()) {
        from_site = SiteOf(visit.external_referrer_url);
      }
      const char* how = HowOf(visit.transition, page.site, from_site);
      const base::TimeDelta time = std::min(visit.visit_duration, kLongestVisit);

      // The numbers are of the whole view; the filters only pick rows.
      ++total;
      spent += time;
      distinct_pages.insert(visit.url_id);
      base::Time::Exploded when;
      visit.visit_time.LocalExplode(&when);
      if (when.hour >= 0 && when.hour < 24) {
        ++hours[when.hour];
      }
      Site& site = sites[page.site];
      ++site.visits;
      site.spent += time;
      ++hows[how];

      if (!ask_.site.empty() && page.site != ask_.site) {
        continue;
      }
      if (!ask_.how.empty() && ask_.how != how) {
        continue;
      }
      if (!text.empty() &&
          base::ToLowerASCII(page.title).find(text) == std::string::npos &&
          base::ToLowerASCII(page.url.spec()).find(text) ==
              std::string::npos) {
        continue;
      }
      rows.push_back({&visit, &page, from, how});
    }

    found_.Set("total", total);
    found_.Set("pages", static_cast<int>(distinct_pages.size()));
    found_.Set("sites", static_cast<int>(sites.size()));
    found_.Set("seconds", static_cast<double>(spent.InSeconds()));
    found_.Set("matched", static_cast<int>(rows.size()));

    base::ListValue day_list;
    for (const auto& [day, count] : days) {
      base::DictValue entry;
      entry.Set("t", day);
      entry.Set("visits", count);
      day_list.Append(std::move(entry));
    }
    found_.Set("days", std::move(day_list));

    base::ListValue hour_list;
    for (int count : hours) {
      hour_list.Append(count);
    }
    found_.Set("hours", std::move(hour_list));

    std::vector<std::pair<std::string, Site>> top(sites.begin(), sites.end());
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) {
      return a.second.visits != b.second.visits
                 ? a.second.visits > b.second.visits
                 : a.first < b.first;
    });
    base::ListValue site_list;
    for (size_t i = 0; i < top.size() && i < kMostSites; ++i) {
      base::DictValue entry;
      entry.Set("site", top[i].first);
      entry.Set("visits", top[i].second.visits);
      entry.Set("seconds", static_cast<double>(top[i].second.spent.InSeconds()));
      site_list.Append(std::move(entry));
    }
    found_.Set("top", std::move(site_list));

    base::DictValue how_dict;
    for (const auto& [how, count] : hows) {
      how_dict.Set(how, count);
    }
    found_.Set("how", std::move(how_dict));

    // One page of rows, newest first (the order they were read in).
    base::ListValue row_list;
    const size_t first = static_cast<size_t>(std::max(0, ask_.offset));
    const size_t most = static_cast<size_t>(std::clamp(ask_.count, 1, kMostRows));
    for (size_t i = first; i < rows.size() && i < first + most; ++i) {
      const Row& row = rows[i];
      base::DictValue entry;
      entry.Set("t", Ms(row.visit->visit_time));
      entry.Set("url", row.page->url.spec());
      entry.Set("title", row.page->title);
      entry.Set("site", row.page->site);
      entry.Set("how", row.how);
      entry.Set("seconds",
                static_cast<double>(
                    std::min(row.visit->visit_duration, kLongestVisit)
                        .InSeconds()));
      if (row.from) {
        entry.Set("from", row.from->title.empty() ? row.from->site
                                                  : row.from->title);
        entry.Set("fromSite", row.from->site);
        entry.Set("fromUrl", row.from->url.spec());
      } else if (row.visit->external_referrer_url.is_valid()) {
        entry.Set("from", SiteOf(row.visit->external_referrer_url));
        entry.Set("fromSite", SiteOf(row.visit->external_referrer_url));
        entry.Set("fromUrl", row.visit->external_referrer_url.spec());
      }
      row_list.Append(std::move(entry));
    }
    found_.Set("rows", std::move(row_list));
    found_.Set("offset", static_cast<int>(first));
    return true;
  }

  void DoneRunOnMainThread() override { std::move(done_).Run(std::move(found_)); }

 private:
  Ask ask_;
  base::OnceCallback<void(base::DictValue)> done_;
  base::DictValue found_;
};

base::Time TimeOf(const base::DictValue& dict, std::string_view key) {
  const std::optional<double> ms = dict.FindDouble(key);
  return ms ? base::Time::FromMillisecondsSinceUnixEpoch(*ms) : base::Time();
}

}  // namespace

MastHistoryHandler::MastHistoryHandler() = default;
MastHistoryHandler::~MastHistoryHandler() = default;

void MastHistoryHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastHistoryHandler::RegisterMessages() {
  On("historyRange", &MastHistoryHandler::HandleRange);
  On("historyForget", &MastHistoryHandler::HandleForget);
  On("historyForgetRange", &MastHistoryHandler::HandleForgetRange);
}

void MastHistoryHandler::OnJavascriptDisallowed() {
  questions_.TryCancelAll();
  weak_factory_.InvalidateWeakPtrs();
}

void MastHistoryHandler::HandleRange(const base::ListValue& args) {
  AllowJavascript();
  if (args.empty() || !args[0].is_dict()) {
    return;
  }
  const base::DictValue& dict = args[0].GetDict();
  const int number = dict.FindInt("number").value_or(0);
  Profile* profile = Profile::FromWebUI(web_ui());
  history::HistoryService* history =
      profile && !profile->IsOffTheRecord()
          ? HistoryServiceFactory::GetForProfile(
                profile, ServiceAccessType::EXPLICIT_ACCESS)
          : nullptr;
  if (!history) {
    // A private window keeps no history, and shows none.
    base::DictValue none;
    none.Set("private", true);
    OnRange(number, std::move(none));
    return;
  }
  Ask ask;
  ask.from = TimeOf(dict, "from");
  ask.to = TimeOf(dict, "to");
  ask.around_from = TimeOf(dict, "aroundFrom");
  ask.around_to = TimeOf(dict, "aroundTo");
  if (ask.from.is_null() || ask.to.is_null() || ask.to <= ask.from) {
    return;
  }
  if (ask.around_from.is_null() || ask.around_to.is_null() ||
      ask.around_to <= ask.around_from) {
    ask.around_from = ask.from;
    ask.around_to = ask.to;
  }
  if (const std::string* text = dict.FindString("text")) {
    ask.text = std::string(base::TrimWhitespaceASCII(*text, base::TRIM_ALL));
  }
  if (const std::string* site = dict.FindString("site")) {
    ask.site = *site;
  }
  if (const std::string* how = dict.FindString("how")) {
    ask.how = *how;
  }
  ask.offset = dict.FindInt("offset").value_or(0);
  ask.count = dict.FindInt("count").value_or(kMostRows);
  // Only the newest question matters: one still being worked on is dropped.
  questions_.TryCancelAll();
  history->ScheduleDBTask(
      FROM_HERE,
      std::make_unique<RangeTask>(
          std::move(ask), base::BindOnce(&MastHistoryHandler::OnRange,
                                         weak_factory_.GetWeakPtr(), number)),
      &questions_);
}

void MastHistoryHandler::OnRange(int number, base::DictValue found) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastHistory", base::Value(number), found);
  }
}

void MastHistoryHandler::HandleForget(const base::ListValue& args) {
  AllowJavascript();
  Profile* profile = Profile::FromWebUI(web_ui());
  if (args.empty() || !args[0].is_string() || !profile ||
      profile->IsOffTheRecord()) {
    return;
  }
  const GURL url(args[0].GetString());
  history::HistoryService* history = HistoryServiceFactory::GetForProfile(
      profile, ServiceAccessType::EXPLICIT_ACCESS);
  if (!url.is_valid() || !history) {
    return;
  }
  history->DeleteURLs({url});
  // The delete is queued on the history thread ahead of the next question,
  // so the page can ask again at once.
  OnForgotten();
}

void MastHistoryHandler::HandleForgetRange(const base::ListValue& args) {
  AllowJavascript();
  Profile* profile = Profile::FromWebUI(web_ui());
  if (args.size() < 2 || !args[0].is_double() || !args[1].is_double() ||
      !profile || profile->IsOffTheRecord()) {
    return;
  }
  const base::Time from =
      base::Time::FromMillisecondsSinceUnixEpoch(args[0].GetDouble());
  const base::Time to =
      base::Time::FromMillisecondsSinceUnixEpoch(args[1].GetDouble());
  history::HistoryService* history = HistoryServiceFactory::GetForProfile(
      profile, ServiceAccessType::EXPLICIT_ACCESS);
  if (!history || to <= from) {
    return;
  }
  history->ExpireHistoryBetween(
      std::set<GURL>(), std::nullopt, from, to, /*user_initiated=*/true,
      base::BindOnce(&MastHistoryHandler::OnForgotten,
                     weak_factory_.GetWeakPtr()),
      &deletes_);
}

void MastHistoryHandler::OnForgotten() {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastHistoryChanged");
  }
}

}  // namespace mast
