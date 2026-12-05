#pragma once

// Which WebKit C API OrionEngineWK is compiled against.
//
// Kagi built Orion against its own fork (kagisearch/webkit), which adds C API
// the stock Windows port does not have. That fork is not public. Community
// builds use stock WebKit/WebKit plus the patches in ports/webkit-win/patches,
// which add part of that API back under the same names.
//
// ORION_WK_KAGI_FORK is 1 when the fork's headers are present and 0 otherwise.
// The fork ships <WebKit/WKURLSchemeHandlerRef.h> and stock WebKit does not.
// The patches add a header of the same name, marked with
// WK_URL_SCHEME_HANDLER_FROM_ORION_PATCHES, so the header without that mark
// identifies the fork. Define ORION_WK_KAGI_FORK on the command line to
// override the detection.
//
// Each patch defines a WK_HAVE_* macro in the header it extends; the
// ORION_WK_HAS_* macros below are 1 when the API is available from either
// the fork or a patch.
//
// Still missing without the fork:
//   - element full screen uses WKPageSetFullScreenClientForTesting
//   - dark appearance uses WKPageSetUseDarkAppearanceForTesting
//   - expected content lengths above 4 GB are reported as unknown

#include <WebKit/WKNavigationActionRef.h>
#include <WebKit/WKPage.h>
#include <WebKit/WKWindowFeaturesRef.h>
#if __has_include(<WebKit/WKURLSchemeHandlerRef.h>)
#include <WebKit/WKURLSchemeHandlerRef.h>
#endif

#ifndef ORION_WK_KAGI_FORK
#if __has_include(<WebKit/WKURLSchemeHandlerRef.h>) && !defined(WK_URL_SCHEME_HANDLER_FROM_ORION_PATCHES)
#define ORION_WK_KAGI_FORK 1
#else
#define ORION_WK_KAGI_FORK 0
#endif
#endif

// WKNavigationActionGetModifiers / GetMouseButton: Ctrl/Shift/middle-click
// on links opens a new tab or window.
#if ORION_WK_KAGI_FORK || defined(WK_HAVE_NAVIGATION_ACTION_MODIFIERS)
#define ORION_WK_HAS_NAVIGATION_MODIFIERS 1
#else
#define ORION_WK_HAS_NAVIGATION_MODIFIERS 0
#endif

// WKWindowFeaturesGet*: window.open() popups open as sized windows.
#if ORION_WK_KAGI_FORK || defined(WK_HAVE_WINDOW_FEATURES_GETTERS)
#define ORION_WK_HAS_WINDOW_FEATURES 1
#else
#define ORION_WK_HAS_WINDOW_FEATURES 0
#endif

// WKPageTakeSnapshotData: tab thumbnails.
#if ORION_WK_KAGI_FORK || defined(WK_HAVE_PAGE_TAKE_SNAPSHOT_DATA)
#define ORION_WK_HAS_SNAPSHOT_DATA 1
#else
#define ORION_WK_HAS_SNAPSHOT_DATA 0
#endif

// WKPageConfigurationSetURLSchemeHandlerForURLScheme and WKURLSchemeTask*:
// chrome-extension:, moz-extension:, extension-proxy: and (debug builds)
// orion-debug: are served. Script worlds and match patterns for extension
// scripts are detected by script_bridge_webkit.cpp from the WK_HAVE_* macros.
#if ORION_WK_KAGI_FORK || defined(WK_HAVE_URL_SCHEME_HANDLER)
#define ORION_WK_HAS_URL_SCHEME_HANDLER 1
#else
#define ORION_WK_HAS_URL_SCHEME_HANDLER 0
#endif
