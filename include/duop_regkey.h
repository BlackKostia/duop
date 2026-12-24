/* include/duop_regkey.h - the public key the package registry is signed with (src/fs/pkg_regsync.c): 64 hex digits, or "" while the project has no
 * registry of its own - then only DUOP_PKG_REGISTRY_KEY counts. The private half is never in this repository (docs/EXTENSIONS_GUIDE.md, section 9). */
#pragma once
#define DUOP_REGISTRY_KEY ""
