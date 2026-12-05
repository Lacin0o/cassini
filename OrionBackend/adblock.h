#pragma once

// Ad and tracker blocking for both engines, over Brave's adblock-rust
// (OrionAdblock/). One engine per process, built from the filter lists
// configured in <dataDir>\filter-lists.json:
//
//   { "version": 2, "enabled": true,
//     "lists": [ { "name": "EasyList", "url": "https://...", "enabled": true }, ... ] }
//
// The file is created with defaults on first run. Lists are downloaded into
// the same directory and refreshed once a day; <dataDir>\custom-filters.txt,
// if present, adds the user's own rules. The compiled engine is cached in
// engine-v<N>.bin. Lists with uBlock Origin's !#if blocks keep the rules
// meant for Chromium, and uBlock Origin's scriptlets (##+js rules) come
// embedded in the library.
//
// Blink checks requests in the app process: start(keepEngine = true).
// WebKit loads pages in its own web processes: the app process only keeps
// the lists and the saved engine current (start(keepEngine = false)), and
// the injected bundle in each web process loads that engine
// (startInWebProcess, reloadEngineIfChanged).
//
// What the blocker does (list downloads, engine builds, the first blocked
// requests and a running count) is written to the log file given to start
// (rewritten each run) or startInWebProcess (appended).

#include <filesystem>
#include <string>

namespace orion::adblock {

// %LOCALAPPDATA%\com.kagi.orion\data\adblock: lists and engine, shared by
// every profile and both engines.
std::filesystem::path defaultDataDir();

// <directory of this process's executable>\<fileName>.
std::filesystem::path logPathNextToExecutable(const wchar_t* fileName);

// App process, once. Loads the saved engine (keepEngine) and refreshes the
// lists and the saved engine on a background thread.
void start(const std::filesystem::path& dataDir, const std::filesystem::path& logPath, bool keepEngine);

// WebKit web process, once: loads the engine the app process saved.
void startInWebProcess(const std::filesystem::path& dataDir, const std::filesystem::path& logPath);

// WebKit web process: picks up an engine saved after startInWebProcess, or
// drops it when blocking was turned off. Cheap when nothing changed.
void reloadEngineIfChanged();

// Any thread. True if the request should be cancelled. requestType is
// adblock-rust's ("script", "image", "subdocument", "xmlhttprequest", ...).
// When a $redirect rule supplies a replacement, returns false and sets
// redirectUrl. Callers never pass top-level documents.
bool shouldBlockRequest(const std::string& url, const std::string& sourceUrl, const char* requestType,
    std::string& redirectUrl);

// How the scripts below report back to the engine glue.
enum class GenericReport {
    // Through console.log("__ORION_MSG__:<message>") (Blink): the cosmetic
    // script sends "adblockGeneric:<json>" (pass <json> to genericHideScript
    // and run the result in the main frame), the scriptlet script
    // "adblockScriptlets:<early|late> <url>" (pass to logMessage).
    ConsoleMessage,
    // In process (WebKit): the cosmetic script calls __orionAdblockGeneric(json),
    // which the caller defines in the script's world to return
    // genericHideCss(json); the scriptlet script's completion value is
    // "early" or "late".
    NativeFunction,
};

// Script that runs the uBlock Origin scriptlets (##+js rules) for a document
// loaded from pageUrl; empty if there are none. The script runs at most once
// per document and only in a document from pageUrl's host; with
// topFrameOnly, only in the top frame. Run it before the page's own scripts;
// it reports "late" when some of them ran first.
std::string scriptletScript(const std::string& pageUrl, bool topFrameOnly, GenericReport report);

// Adds a line to the log (the first lines only, for diagnostics).
void logMessage(const std::string& message);

// Script that hides ad elements in a document loaded from pageUrl; empty if
// there is nothing to hide. Safe to run more than once per document. In the
// main frame the script also reports the page's classes and ids (see
// GenericReport).
std::string cosmeticScript(const std::string& pageUrl, bool isMainFrame, GenericReport report);

// CSS hiding the elements that generic rules match, for the classes and ids
// reported by cosmeticScript; empty if none match.
std::string genericHideCss(const std::string& requestJson);

// Script that adds genericHideCss(requestJson) to the document.
std::string genericHideScript(const std::string& requestJson);

} // namespace orion::adblock
