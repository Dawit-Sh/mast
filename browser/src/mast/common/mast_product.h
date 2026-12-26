// Copyright 2026 The Mast Authors

#ifndef MAST_COMMON_MAST_PRODUCT_H_
#define MAST_COMMON_MAST_PRODUCT_H_

// The browser's name, in one place.
//
// The code is called "mast" throughout (the folder, the namespace, the names of
// settings): that is the project this browser grew from, and those names are
// never shown to anyone. What people see comes from here:
//
//   - the browser's own pages write {{NAME}} (mast_pages.cc fills it in),
//   - menus, tooltips and info bars use kProductName,
//   - the pages live at chrome://<host>/..., shown and typed as <scheme>://,
//   - and at build time remote/product.py reads these lines for the installer,
//     the Windows identity and Chromium's own strings (substitute-names.py).
//
// To give a fork its own name: change the five lines below and the BRANDING
// file (src/overrides/chrome/app/theme/chromium/BRANDING), draw the icons with
// tools/brand.py, and build. docs/ARCHITECTURE.md, "The name", has the list.
#define MAST_PRODUCT_NAME "Deck"
#define MAST_PAGES_HOST "deck"
#define MAST_PAGES_SCHEME "deck"
// Linux: the package, the menu entry (<id>.desktop), and the profile's folder
// (~/.config/<id>). Not just "deck": other programs are called that.
#define MAST_LINUX_ID "deck-browser"

// What the same things were called before. Addresses written with them (in a
// bookmark, in a saved session) still open the same pages.
#define MAST_OLD_PAGES_HOST "mast"
#define MAST_OLD_PAGES_SCHEME "mast"

namespace mast {

inline constexpr char kProductName[] = MAST_PRODUCT_NAME;
inline constexpr char16_t kProductName16[] = u"" MAST_PRODUCT_NAME;

// chrome://deck/spaces is kPagesHost "deck" and the page "spaces".
inline constexpr char kPagesHost[] = MAST_PAGES_HOST;
inline constexpr char kOldPagesHost[] = MAST_OLD_PAGES_HOST;
inline constexpr char kPagesUrl[] = "chrome://" MAST_PAGES_HOST "/";
inline constexpr char kOldPagesUrl[] = "chrome://" MAST_OLD_PAGES_HOST "/";

// deck://settings is chrome://settings (mast/browser/mast_scheme.h).
inline constexpr char kPagesScheme[] = MAST_PAGES_SCHEME;
inline constexpr char kOldPagesScheme[] = MAST_OLD_PAGES_SCHEME;

}  // namespace mast

#endif  // MAST_COMMON_MAST_PRODUCT_H_
