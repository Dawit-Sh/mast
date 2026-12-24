// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_SLEEP_H_
#define MAST_BROWSER_UI_MAST_SLEEP_H_

#include <memory>

#include "components/tabs/public/tab_interface.h"
#include "ui/menus/simple_menu_model.h"

class BrowserWindowInterface;
class Profile;

namespace content {
class WebContents;
}  // namespace content

// Tab sleeping: a browser with thirty tabs open shouldn't hold thirty pages in
// memory.
//
// A tab that is left alone goes to sleep by itself: its page is dropped from
// memory, the tab stays where it is with its name and icon, and it loads again
// when you open it. This is Chromium's Memory Saver, which ships switched off
// and waits 2 to 6 hours. Mast turns it on the first time it runs and waits 30
// minutes, or the time picked on chrome://mast/spaces (Memory).
//
// What stays awake is Chromium's call, and Mast keeps it: the tab in front of
// each window (so a workspace that is off screen opens at once), pinned tabs,
// tabs that play sound, are in a call or share a screen, tabs with a form half
// filled in, and sites allowed to send notifications.
//
// A restart brings every tab back but loads only the ones in front; the rest
// load when they are opened (Chromium loads up to 20 in the background).
//
// "Sleep" on a tab's menu puts that tab, or every other tab of the window, to
// sleep now.
namespace mast {

// Once, before a window's tabs exist (OnBrowserWindowReady): turns Memory
// Saver on the first time Mast runs and publishes the settings where
// Chromium's policies read them (mast/common/mast_sleep_state.h). Calling it
// again is free.
void StartSleep();

// The time a tab is left alone before it sleeps, in minutes; 0 if tabs never
// sleep by themselves (Memory Saver is off). Setting 0 turns Memory Saver off;
// a time turns it on and starts every background tab's wait afresh.
int SleepMinutes();
void SetSleepMinutes(int minutes);

// The most tabs left awake at once; 0 for no limit. When more are loaded,
// the ones not looked at for the longest go to sleep within a few seconds,
// whatever the sleep time says, so a computer with little memory can hold
// many tabs. The tab in front of each window, pinned tabs, tabs that play
// sound, are recorded or shared, and tabs with a form the user has started
// stay awake, and count. No limit unless the computer has little memory the
// first time Mast runs (StartSleep) or the user sets one, and none while
// tabs never sleep (SleepMinutes() is 0).
int MaxAwakeTabs();
void SetMaxAwakeTabs(int tabs);

// Whether a tab brought back by a restart waits until it is opened.
bool RestoredTabsWaitSetting();
void SetRestoredTabsWaitSetting(bool wait);

// True if the tab's page is out of memory.
bool IsAsleep(content::WebContents* contents);
// Puts a tab to sleep now. False if it stays awake: it is in front, already
// asleep, plays sound, is being recorded or shared, or shows a video in
// picture-in-picture.
bool SleepTab(content::WebContents* contents);
// The same for every tab of the window but the one in front. Returns how many
// went to sleep.
int SleepOtherTabs(BrowserWindowInterface* browser);

// For the settings page: the profile's tabs, and how many are asleep.
struct SleepCount {
  int tabs = 0;
  int asleep = 0;
};
SleepCount CountSleeping(Profile* profile);

// "Sleep" on a tab's menu: this tab, and the window's other tabs.
std::unique_ptr<ui::SimpleMenuModel> SleepMenuForTab(
    BrowserWindowInterface* browser,
    tabs::TabHandle tab);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_SLEEP_H_
