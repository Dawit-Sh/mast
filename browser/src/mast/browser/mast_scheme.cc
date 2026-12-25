// Copyright 2026 The Mast Authors

#include "mast/browser/mast_scheme.h"

#include <string>
#include <string_view>

#include "content/public/common/url_constants.h"
#include "url/gurl.h"

namespace mast {

bool HandleMastScheme(GURL* url, content::BrowserContext* browser_context) {
  for (std::string_view scheme : {std::string_view(kPagesScheme),
                                  std::string_view(kOldPagesScheme)}) {
    if (!url->SchemeIs(scheme)) {
      continue;
    }
    // Swap the scheme textually: everything after "deck:" stays as typed.
    const std::string spec = url->spec();
    *url = GURL(std::string(content::kChromeUIScheme) +
                spec.substr(scheme.size()));
    break;
  }
  return false;
}

}  // namespace mast
