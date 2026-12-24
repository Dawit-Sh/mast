// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_CONTAINER_CHIP_H_
#define MAST_BROWSER_UI_MAST_CONTAINER_CHIP_H_

#include "base/memory/raw_ptr.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "components/prefs/pref_change_registrar.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_header_macros.h"

class BrowserWindowInterface;

namespace mast {

// The toolbar's container chip: when the tab in front is in a container, a
// dot in the container's colour and the container's name, after the address
// bar. The line of colour under a tab says which tabs belong together; this
// says what the one in front is called. A ring instead of a dot: the
// container is temporary. A click opens the container on chrome://mast/spaces.
// Hidden for a plain tab, so the toolbar is unchanged for anyone who doesn't
// use containers.
class MastContainerChip : public ToolbarButton, public TabStripModelObserver {
  METADATA_HEADER(MastContainerChip, ToolbarButton)

 public:
  explicit MastContainerChip(BrowserWindowInterface* browser);
  MastContainerChip(const MastContainerChip&) = delete;
  MastContainerChip& operator=(const MastContainerChip&) = delete;
  ~MastContainerChip() override;

  // ToolbarButton:
  void UpdateIcon() override;

  // TabStripModelObserver:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;

 private:
  // Another tab is in front, or the list of containers changed.
  void Refresh();
  void ShowContainers();

  const raw_ptr<BrowserWindowInterface> browser_;
  PrefChangeRegistrar prefs_;
  SkColor color_ = SK_ColorTRANSPARENT;
  bool temporary_ = false;
};

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_CONTAINER_CHIP_H_
