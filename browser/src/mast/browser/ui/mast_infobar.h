// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_INFOBAR_H_
#define MAST_BROWSER_UI_MAST_INFOBAR_H_

#include <memory>
#include <utility>

#include "chrome/browser/infobars/confirm_infobar_creation_allowlist.h"
#include "chrome/browser/infobars/confirm_infobar_creator.h"
#include "components/infobars/core/confirm_infobar_delegate.h"
#include "components/infobars/core/infobar.h"

namespace mast {

// Mast's yes/no bars (Widevine on request, the update check). Since 159,
// Chromium lets only the classes its allowlist names create one
// (confirm_infobar_creation_allowlist.h); make-patches.py adds this class.
class MastInfoBar {
 public:
  static std::unique_ptr<infobars::InfoBar> Create(
      std::unique_ptr<ConfirmInfoBarDelegate> delegate) {
    return CreateConfirmInfoBar(ConfirmInfoBarCreationAllowlist::GetPassKey(),
                                std::move(delegate));
  }
};

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_INFOBAR_H_
