// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_MAST_SCHEME_H_
#define MAST_BROWSER_MAST_SCHEME_H_

#include "mast/common/mast_product.h"

class GURL;

namespace content {
class BrowserContext;
}  // namespace content

namespace mast {

// deck:// is how the browser's own pages are addressed (deck://settings,
// deck://deck/spaces). Internally they stay chrome:// pages; the address bar
// shows them as deck:// (location_bar_model_impl.cc), and typing deck:// opens
// them. The scheme the browser had before (mast://) is still understood when
// typed. The names are in mast/common/mast_product.h.
inline constexpr char kMastScheme[] = MAST_PAGES_SCHEME;

// A BrowserURLHandler forward rewrite: deck://x -> chrome://x. Returns false so
// Chromium's own handlers still see the rewritten URL.
bool HandleMastScheme(GURL* url, content::BrowserContext* browser_context);

}  // namespace mast

#endif  // MAST_BROWSER_MAST_SCHEME_H_
