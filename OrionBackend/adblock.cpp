#include "pch.h"
#include "adblock.h"

#include "orion_adblock.h"

#include <urlmon.h>
#include <wininet.h>
#include <yyjson.h>

#include <share.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

namespace orion::adblock {

namespace fs = std::filesystem;

namespace {

// Defaults written to filter-lists.json on first run: EasyList and
// EasyPrivacy (also the core's defaults, core/filter_list_metadata.cpp), the
// lists uBlock Origin enables by default, AdGuard's site-specific rules and
// the Czech and Slovak list.
const char* const kDefaultConfig = R"json({
  "version": 2,
  "enabled": true,
  "lists": [
    { "name": "EasyList", "url": "https://easylist.to/easylist/easylist.txt", "enabled": true },
    { "name": "EasyPrivacy", "url": "https://easylist.to/easylist/easyprivacy.txt", "enabled": true },
    { "name": "uBlock filters", "url": "https://ublockorigin.github.io/uAssetsCDN/filters/filters.min.txt", "enabled": true },
    { "name": "uBlock filters - Privacy", "url": "https://ublockorigin.github.io/uAssetsCDN/filters/privacy.min.txt", "enabled": true },
    { "name": "uBlock filters - Badware risks", "url": "https://ublockorigin.github.io/uAssetsCDN/filters/badware.min.txt", "enabled": true },
    { "name": "uBlock filters - Unbreak", "url": "https://ublockorigin.github.io/uAssetsCDN/filters/unbreak.min.txt", "enabled": true },
    { "name": "uBlock filters - Quick fixes", "url": "https://ublockorigin.github.io/uAssetsCDN/filters/quick-fixes.min.txt", "enabled": true },
    { "name": "AdGuard Base (Site-Specific)", "url": "https://raw.githubusercontent.com/AdguardTeam/AdguardFilters/master/BaseFilter/sections/specific.txt", "enabled": true },
    { "name": "EasyList Czech and Slovak", "url": "https://raw.githubusercontent.com/tomasko126/easylistczechandslovak/master/filters.txt", "enabled": true }
  ]
}
)json";

// filter-lists.json without "version" (version 1) predates the uBlock Origin
// lists; loadConfig adds the default lists it lacks and sets the version.
constexpr int kConfigVersion = 2;

// The compiled engine. Renamed whenever the library parses lists differently
// (v2: !#if blocks; v3: scriptlet permissions), so an engine from an older
// build is rebuilt; the old file is used until then and removed afterwards.
const char* const kEngineFile = "engine-v3.bin";
const char* const kLegacyEngineFiles[] = { "engine-v2.bin", "engine.bin" };

// Lists allowed to use uBlock Origin's trusted-* scriptlets, as in uBlock
// Origin: its own lists and the user's custom filters.
const char* const kTrustedListPrefix = "https://ublockorigin.github.io/";

constexpr auto kRefreshInterval = std::chrono::hours(24);

struct EngineDeleter {
    void operator()(OrionAdblockEngine* engine) const { orion_adblock_engine_free(engine); }
};
using EnginePtr = std::shared_ptr<OrionAdblockEngine>;

std::mutex g_engineMutex;
EnginePtr g_engine;                    // guarded by g_engineMutex
std::atomic<bool> g_enabled { false }; // blocking on in this process
std::atomic<bool> g_started { false };

// Web process: where the engine comes from, and the saved engine it holds.
fs::path g_webDataDir;
fs::file_time_type g_webEngineTime {};

// The log file (see adblock.h).
std::mutex g_logMutex;
FILE* g_log = nullptr; // guarded by g_logMutex
std::string g_logPrefix;
std::atomic<long> g_checked { 0 };
std::atomic<long> g_blocked { 0 };
std::atomic<long> g_uncheckedBeforeReady { 0 };
std::atomic<long> g_cosmeticPages { 0 };
std::atomic<long> g_scriptletPages { 0 };
constexpr long kLoggedBlocks = 30;
constexpr long kBlockCountEvery = 500;

void openLog(const fs::path& path, bool append)
{
    std::lock_guard lock(g_logMutex);
    if (!g_log && !path.empty())
        g_log = _wfsopen(path.c_str(), append ? L"a" : L"w", _SH_DENYNO);
}

void note(const char* format, ...)
{
    std::lock_guard lock(g_logMutex);
    if (!g_log)
        return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    fprintf(g_log, "%02u:%02u:%02u.%03u  %s", static_cast<unsigned>(now.wHour), static_cast<unsigned>(now.wMinute),
        static_cast<unsigned>(now.wSecond), static_cast<unsigned>(now.wMilliseconds), g_logPrefix.c_str());
    va_list args;
    va_start(args, format);
    vfprintf(g_log, format, args);
    va_end(args);
    fputc('\n', g_log);
    fflush(g_log);
}

std::string shorten(const std::string& url)
{
    return url.size() > 160 ? url.substr(0, 157) + "..." : url;
}

long long fileSize(const fs::path& path)
{
    std::error_code ec;
    auto size = fs::file_size(path, ec);
    return ec ? -1 : static_cast<long long>(size);
}

EnginePtr currentEngine()
{
    std::lock_guard lock(g_engineMutex);
    return g_engine;
}

void setEngine(OrionAdblockEngine* engine)
{
    EnginePtr next;
    if (engine)
        next = EnginePtr(engine, EngineDeleter {});
    std::lock_guard lock(g_engineMutex);
    g_engine = std::move(next);
}

// JSON string literal for value, safe to embed in a script.
std::string jsString(const std::string& value)
{
    std::string out = "\"";
    for (size_t i = 0; i < value.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '<': out += "\\u003c"; break;
        default:
            if (c < 0x20) {
                char escaped[8];
                snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
                out += escaped;
            } else if (c == 0xE2 && i + 2 < value.size() && static_cast<unsigned char>(value[i + 1]) == 0x80
                && (static_cast<unsigned char>(value[i + 2]) == 0xA8 || static_cast<unsigned char>(value[i + 2]) == 0xA9)) {
                // U+2028 and U+2029 end a line in older JavaScript.
                out += static_cast<unsigned char>(value[i + 2]) == 0xA8 ? "\\u2028" : "\\u2029";
                i += 2;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out + "\"";
}

// The host of an http(s) URL, or empty.
std::string hostOf(const std::string& url)
{
    size_t start = url.find("://");
    if (start == std::string::npos)
        return {};
    start += 3;
    size_t end = url.find_first_of("/?#", start);
    std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (size_t at = authority.rfind('@'); at != std::string::npos)
        authority = authority.substr(at + 1);
    if (!authority.empty() && authority.front() == '[')
        return authority.substr(0, authority.find(']') + 1);
    return authority.substr(0, authority.find(':'));
}

// Strings that yyjson writes come from this module's heap, so they are freed
// here (yyjson.dll may use another C runtime in Debug builds).
const yyjson_alc kWriteAllocator = {
    [](void*, size_t size) { return malloc(size); },
    [](void*, void* ptr, size_t, size_t size) { return realloc(ptr, size); },
    [](void*, void* ptr) { free(ptr); },
    nullptr,
};

std::string writeJson(const yyjson_mut_doc* doc, yyjson_write_flag flags)
{
    size_t length = 0;
    char* json = yyjson_mut_write_opts(doc, flags, &kWriteAllocator, &length, nullptr);
    std::string result = json ? std::string(json, length) : std::string();
    free(json);
    return result;
}

std::string writeJson(const yyjson_val* value)
{
    size_t length = 0;
    char* json = yyjson_val_write_opts(value, 0, &kWriteAllocator, &length, nullptr);
    std::string result = json ? std::string(json, length) : std::string();
    free(json);
    return result;
}

std::string jsonString(yyjson_val* object, const char* key)
{
    const char* value = yyjson_get_str(yyjson_obj_get(object, key));
    return value ? value : "";
}

struct ListConfig {
    std::string name;
    std::string url;
};

// A list on disk and its scriptlet permissions (orion_adblock.h).
struct ListFile {
    fs::path path;
    uint8_t permission = 0;
};

bool readFile(const fs::path& path, std::string& out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    out = std::move(buffer).str();
    return true;
}

bool writeFileAtomically(const fs::path& path, const void* data, size_t size)
{
    fs::path tmp = path;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!out)
            return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

// File name for a list: its name, reduced to safe characters.
fs::path listPath(const fs::path& dataDir, const std::string& name)
{
    std::string safe;
    for (char c : name)
        safe += (isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
    return dataDir / (safe + ".txt");
}

// filter-lists.json text with the default lists it lacks (matched by URL)
// appended and "version" set to kConfigVersion; empty if text is not a
// configuration.
std::string upgradeConfig(const std::string& text)
{
    yyjson_doc* doc = yyjson_read(text.data(), text.size(), YYJSON_READ_ALLOW_TRAILING_COMMAS);
    yyjson_doc* defaults = yyjson_read(kDefaultConfig, strlen(kDefaultConfig), 0);
    std::string result;
    if (doc && defaults && yyjson_is_obj(yyjson_doc_get_root(doc))) {
        yyjson_mut_doc* config = yyjson_doc_mut_copy(doc, nullptr);
        yyjson_mut_val* root = config ? yyjson_mut_doc_get_root(config) : nullptr;
        if (root) {
            yyjson_mut_val* lists = yyjson_mut_obj_get(root, "lists");
            if (!yyjson_mut_is_arr(lists)) {
                yyjson_mut_obj_remove_key(root, "lists");
                lists = yyjson_mut_arr(config);
                yyjson_mut_obj_add_val(config, root, "lists", lists);
            }
            yyjson_val* defaultLists = yyjson_obj_get(yyjson_doc_get_root(defaults), "lists");
            size_t index, count;
            yyjson_val* item;
            yyjson_arr_foreach(defaultLists, index, count, item) {
                std::string url = jsonString(item, "url");
                bool present = false;
                size_t existingIndex, existingCount;
                yyjson_mut_val* existing;
                yyjson_mut_arr_foreach(lists, existingIndex, existingCount, existing) {
                    const char* existingUrl = yyjson_mut_get_str(yyjson_mut_obj_get(existing, "url"));
                    if (existingUrl && url == existingUrl)
                        present = true;
                }
                if (!present) {
                    yyjson_mut_arr_append(lists, yyjson_val_mut_copy(config, item));
                    note("filter-lists.json: added %s", jsonString(item, "name").c_str());
                }
            }
            yyjson_mut_obj_remove_key(root, "version");
            yyjson_mut_obj_add_int(config, root, "version", kConfigVersion);
            result = writeJson(config, YYJSON_WRITE_PRETTY);
            if (!result.empty())
                result += '\n';
        }
        yyjson_mut_doc_free(config);
    }
    yyjson_doc_free(defaults);
    yyjson_doc_free(doc);
    return result;
}

bool loadConfig(const fs::path& dataDir, std::vector<ListConfig>& lists, bool& enabled)
{
    fs::path configPath = dataDir / "filter-lists.json";
    std::string text;
    if (!readFile(configPath, text)) {
        writeFileAtomically(configPath, kDefaultConfig, strlen(kDefaultConfig));
        text = kDefaultConfig;
    }
    yyjson_doc* doc = yyjson_read(text.data(), text.size(), YYJSON_READ_ALLOW_TRAILING_COMMAS);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        note("ERROR: %ls is not valid JSON; blocking is off", configPath.c_str());
        return false;
    }
    yyjson_val* version = yyjson_obj_get(root, "version");
    if (!yyjson_is_int(version) || yyjson_get_int(version) < kConfigVersion) {
        std::string upgraded = upgradeConfig(text);
        yyjson_doc* upgradedDoc = upgraded.empty() ? nullptr : yyjson_read(upgraded.data(), upgraded.size(), 0);
        if (upgradedDoc && yyjson_is_obj(yyjson_doc_get_root(upgradedDoc))) {
            writeFileAtomically(configPath, upgraded.data(), upgraded.size());
            note("filter-lists.json updated to version %d", kConfigVersion);
            yyjson_doc_free(doc);
            doc = upgradedDoc;
            root = yyjson_doc_get_root(doc);
        } else {
            yyjson_doc_free(upgradedDoc);
        }
    }

    yyjson_val* enabledValue = yyjson_obj_get(root, "enabled");
    enabled = !yyjson_is_bool(enabledValue) || yyjson_get_bool(enabledValue);
    size_t index, count;
    yyjson_val* item;
    yyjson_arr_foreach(yyjson_obj_get(root, "lists"), index, count, item) {
        yyjson_val* itemEnabled = yyjson_obj_get(item, "enabled");
        if (!yyjson_is_obj(item) || (yyjson_is_bool(itemEnabled) && !yyjson_get_bool(itemEnabled)))
            continue;
        ListConfig list { jsonString(item, "name"), jsonString(item, "url") };
        if (!list.name.empty() && !list.url.empty())
            lists.push_back(std::move(list));
    }
    yyjson_doc_free(doc);
    return true;
}

bool isStale(const fs::path& path)
{
    std::error_code ec;
    auto modified = fs::last_write_time(path, ec);
    if (ec)
        return true;
    return fs::file_time_type::clock::now() - modified > kRefreshInterval;
}

// Downloads url to path, bypassing the WinINet cache. Keeps the old file on
// failure.
bool download(const std::string& url, const fs::path& path)
{
    std::wstring wideUrl(url.begin(), url.end());
    fs::path tmp = path;
    tmp += L".download";
    DeleteUrlCacheEntryW(wideUrl.c_str());
    auto started = std::chrono::steady_clock::now();
    HRESULT hr = URLDownloadToFileW(nullptr, wideUrl.c_str(), tmp.c_str(), 0, nullptr);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    std::error_code ec;
    if (FAILED(hr) || fs::file_size(tmp, ec) == 0) {
        fs::remove(tmp, ec);
        note("  download FAILED (0x%08lx) after %lld ms: %s", static_cast<unsigned long>(hr), static_cast<long long>(ms), url.c_str());
        return false;
    }
    long long size = fileSize(tmp);
    fs::rename(tmp, path, ec);
    if (ec) {
        note("  download saved but renaming failed: %s", ec.message().c_str());
        return false;
    }
    note("  downloaded %lld bytes in %lld ms", size, static_cast<long long>(ms));
    return true;
}

OrionAdblockEngine* buildEngine(const std::vector<ListFile>& files)
{
    std::vector<std::string> texts;
    std::vector<uint8_t> permissions;
    for (const auto& file : files) {
        std::string text;
        if (readFile(file.path, text) && !text.empty()) {
            texts.push_back(std::move(text));
            permissions.push_back(file.permission);
        }
    }
    std::vector<const uint8_t*> data;
    std::vector<size_t> lengths;
    for (const auto& text : texts) {
        data.push_back(reinterpret_cast<const uint8_t*>(text.data()));
        lengths.push_back(text.size());
    }
    return orion_adblock_engine_new(data.data(), lengths.data(), permissions.data(), data.size());
}

// Adds uBlock Origin's scriptlets and redirect resources, which a saved
// engine does not keep. Call before the engine is shared.
void addResources(OrionAdblockEngine* engine)
{
    int32_t count = orion_adblock_engine_use_builtin_resources(engine);
    if (count < 0)
        note("ERROR: uBlock Origin scriptlets could not be loaded; ##+js rules do nothing");
    else
        note("uBlock Origin scriptlets and redirect resources: %d", static_cast<int>(count));
}

// A saved engine with its resources, or null.
OrionAdblockEngine* loadSavedEngine(const fs::path& path)
{
    std::string data;
    if (!readFile(path, data))
        return nullptr;
    auto* engine = orion_adblock_engine_deserialize(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    if (!engine) {
        note("%ls could not be loaded (%zu bytes)", path.filename().c_str(), data.size());
        return nullptr;
    }
    addResources(engine);
    note("%ls loaded (%zu bytes): blocking is ON", path.filename().c_str(), data.size());
    return engine;
}

void saveEngine(const fs::path& enginePath, const OrionAdblockEngine* engine)
{
    size_t size = 0;
    uint8_t* bytes = orion_adblock_engine_serialize(engine, &size);
    if (!bytes)
        return;
    writeFileAtomically(enginePath, bytes, size);
    orion_adblock_bytes_free(bytes, size);
}

void refresh(fs::path dataDir, bool keepEngine)
{
    std::error_code ec;
    fs::create_directories(dataDir, ec);
    fs::path enginePath = dataDir / kEngineFile;

    std::vector<ListConfig> lists;
    bool enabled = true;
    if (!loadConfig(dataDir, lists, enabled))
        return;
    if (!enabled) {
        g_enabled = false;
        setEngine(nullptr);
        // Web processes find no saved engine and block nothing either.
        fs::remove(enginePath, ec);
        note("disabled in filter-lists.json (\"enabled\": false); nothing is blocked");
        return;
    }
    note("%zu list(s) enabled in filter-lists.json", lists.size());

    // Start blocking right away with the engine from the last run, or with
    // one from an older build until the current one is built.
    if (keepEngine) {
        std::vector<fs::path> cacheFiles { enginePath };
        for (const char* legacy : kLegacyEngineFiles)
            cacheFiles.push_back(dataDir / legacy);
        for (const auto& cacheFile : cacheFiles) {
            if (!currentEngine())
                setEngine(loadSavedEngine(cacheFile));
        }
        if (!currentEngine())
            note("no saved engine yet: nothing is blocked until the lists are downloaded");
    }

    // Refresh stale lists; rebuild when a list or the configuration changed.
    auto engineTime = fs::last_write_time(enginePath, ec);
    bool changed = static_cast<bool>(ec);
    if (fs::last_write_time(dataDir / "filter-lists.json", ec) > engineTime)
        changed = true;

    std::vector<ListFile> files;
    for (const auto& list : lists) {
        fs::path path = listPath(dataDir, list.name);
        if (isStale(path)) {
            note("%s: downloading", list.name.c_str());
            if (download(list.url, path))
                changed = true;
        } else {
            note("%s: up to date (%lld bytes)", list.name.c_str(), fileSize(path));
        }
        if (fs::exists(path, ec))
            files.push_back({ path, list.url.starts_with(kTrustedListPrefix) ? uint8_t(ORION_ADBLOCK_PERMISSION_TRUSTED) : uint8_t(0) });
        else
            note("%s: no copy on disk, skipped", list.name.c_str());
    }
    fs::path customPath = dataDir / "custom-filters.txt";
    if (fs::exists(customPath, ec)) {
        note("custom-filters.txt: %lld bytes", fileSize(customPath));
        files.push_back({ customPath, ORION_ADBLOCK_PERMISSION_TRUSTED });
        if (fs::last_write_time(customPath, ec) > engineTime)
            changed = true;
    }
    if (!changed) {
        note("lists unchanged; keeping %s", kEngineFile);
        return;
    }
    if (files.empty()) {
        note("ERROR: no list could be downloaded; nothing is blocked (check the internet connection)");
        return;
    }

    auto started = std::chrono::steady_clock::now();
    OrionAdblockEngine* engine = buildEngine(files);
    if (!engine) {
        note("ERROR: building the engine failed");
        return;
    }
    saveEngine(enginePath, engine);
    for (const char* legacy : kLegacyEngineFiles)
        fs::remove(dataDir / legacy, ec);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    note("engine built from %zu list(s) in %lld ms, %s %lld bytes", files.size(), static_cast<long long>(ms),
        kEngineFile, fileSize(enginePath));
    if (keepEngine) {
        addResources(engine);
        setEngine(engine);
        note("blocking is ON");
    } else {
        orion_adblock_engine_free(engine);
        note("saved for the web processes (adblock-webkit.log)");
    }
}

// Adds a stylesheet once the document has a root element.
const char* const kAddStyleJs = R"js(
var add = function (css) {
    var s = document.createElement('style');
    s.setAttribute('data-orion-adblock', '');
    s.textContent = css;
    (document.head || document.documentElement).appendChild(s);
};
var whenReady = function (fn) {
    if (document.documentElement) { fn(); return; }
    new MutationObserver(function (m, o) {
        if (document.documentElement) { o.disconnect(); fn(); }
    }).observe(document, { childList: true });
};
)js";

// Reports classes and ids not reported before (with `report`), at
// DOMContentLoaded and then at most once a second while the page changes.
const char* const kCollectJs = R"js(
var seenClasses = new Set(), seenIds = new Set();
var collect = function () {
    var classes = [], ids = [];
    var nodes = document.querySelectorAll('[class],[id]');
    for (var i = 0; i < nodes.length; i++) {
        var n = nodes[i];
        if (n.id && !seenIds.has(n.id)) { seenIds.add(n.id); ids.push(n.id); }
        var list = n.classList;
        for (var j = 0; list && j < list.length; j++) {
            if (!seenClasses.has(list[j])) { seenClasses.add(list[j]); classes.push(list[j]); }
        }
    }
    if (classes.length || ids.length)
        report(JSON.stringify({ classes: classes, ids: ids, exceptions: exceptions }));
};
var pending = false;
var schedule = function () {
    if (pending) return;
    pending = true;
    setTimeout(function () { pending = false; collect(); }, 1000);
};
var observe = function () {
    collect();
    new MutationObserver(schedule).observe(document.documentElement, { childList: true, subtree: true, attributes: true, attributeFilter: ['class', 'id'] });
};
if (document.readyState === 'loading')
    document.addEventListener('DOMContentLoaded', observe, { once: true });
else
    observe();
)js";

// "sel { display: none !important; }" per selector, so one invalid selector
// only drops its own rule.
std::string hideCss(yyjson_val* selectors)
{
    std::string css;
    size_t index, count;
    yyjson_val* item;
    yyjson_arr_foreach(selectors, index, count, item) {
        const char* selector = yyjson_get_str(item);
        if (!selector || !*selector || strpbrk(selector, "{}"))
            continue;
        css += selector;
        css += " { display: none !important; }\n";
    }
    return css;
}

// The engine's cosmetic resources for pageUrl, or null; free with
// yyjson_doc_free.
yyjson_doc* cosmeticResources(const std::string& pageUrl)
{
    if (!g_enabled || !(pageUrl.starts_with("http://") || pageUrl.starts_with("https://")))
        return nullptr;
    EnginePtr engine = currentEngine();
    if (!engine)
        return nullptr;
    char* json = orion_adblock_url_cosmetic_resources(engine.get(), pageUrl.c_str());
    if (!json)
        return nullptr;
    yyjson_doc* doc = yyjson_read(json, strlen(json), 0);
    orion_adblock_string_free(json);
    if (doc && !yyjson_is_obj(yyjson_doc_get_root(doc))) {
        yyjson_doc_free(doc);
        return nullptr;
    }
    return doc;
}

} // namespace

fs::path defaultDataDir()
{
    wchar_t buffer[MAX_PATH];
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    fs::path base = (length > 0 && length < MAX_PATH) ? fs::path(buffer) : fs::temp_directory_path();
    return base / L"com.kagi.orion" / L"data" / L"adblock";
}

fs::path logPathNextToExecutable(const wchar_t* fileName)
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD copied = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (copied < path.size()) {
            path.resize(copied);
            break;
        }
        path.resize(path.size() * 2);
    }
    return fs::path(path).parent_path() / fileName;
}

void start(const fs::path& dataDir, const fs::path& logPath, bool keepEngine)
{
    if (g_started.exchange(true))
        return;
    openLog(logPath, false);
    note("adblock started; data directory: %ls", dataDir.c_str());
    g_enabled = true;
    std::thread([dataDir, keepEngine] {
        // URLDownloadToFileW needs COM on its thread.
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try {
            refresh(dataDir, keepEngine);
        } catch (const std::exception& e) {
            note("ERROR: refresh failed: %s", e.what());
        }
        if (SUCCEEDED(com))
            CoUninitialize();
    }).detach();
}

void startInWebProcess(const fs::path& dataDir, const fs::path& logPath)
{
    if (g_started.exchange(true))
        return;
    g_logPrefix = "[web process " + std::to_string(GetCurrentProcessId()) + "] ";
    openLog(logPath, true);
    g_webDataDir = dataDir;
    g_enabled = true;
    reloadEngineIfChanged();
}

void reloadEngineIfChanged()
{
    if (g_webDataDir.empty())
        return;
    fs::path enginePath = g_webDataDir / kEngineFile;
    std::error_code ec;
    auto modified = fs::last_write_time(enginePath, ec);
    if (ec) {
        // Not built yet, or blocking was turned off.
        if (currentEngine()) {
            setEngine(nullptr);
            g_webEngineTime = {};
            note("%s is gone: blocking is OFF", kEngineFile);
        }
        return;
    }
    if (currentEngine() && modified == g_webEngineTime)
        return;
    if (auto* engine = loadSavedEngine(enginePath)) {
        setEngine(engine);
        g_webEngineTime = modified;
    }
}

bool shouldBlockRequest(const std::string& url, const std::string& sourceUrl, const char* requestType,
    std::string& redirectUrl)
{
    redirectUrl.clear();
    if (!g_enabled)
        return false;
    if (!url.starts_with("http://") && !url.starts_with("https://") && !url.starts_with("ws"))
        return false;
    EnginePtr engine = currentEngine();
    if (!engine) {
        if (g_uncheckedBeforeReady++ == 0)
            note("first page request arrived before the engine was ready; not blocked: %s", shorten(url).c_str());
        return false;
    }
    if (g_checked++ == 0)
        note("first request checked with the engine; %ld earlier request(s) went unchecked",
            g_uncheckedBeforeReady.load());

    OrionAdblockCheckResult result {};
    if (!orion_adblock_check_request(engine.get(), url.c_str(), sourceUrl.empty() ? url.c_str() : sourceUrl.c_str(),
            requestType, &result))
        return false;
    bool blocked = result.blocked;
    if (result.redirect) {
        redirectUrl = result.redirect;
        blocked = false;
    }
    orion_adblock_string_free(result.redirect);
    orion_adblock_string_free(result.rewritten_url);
    if (blocked || !redirectUrl.empty()) {
        long count = ++g_blocked;
        if (count <= kLoggedBlocks)
            note("%s %s: %s", blocked ? "blocked" : "redirected", requestType, shorten(url).c_str());
        else if (count % kBlockCountEvery == 0)
            note("%ld requests blocked so far (of %ld checked)", count, g_checked.load());
    }
    return blocked;
}

std::string scriptletScript(const std::string& pageUrl, bool topFrameOnly, GenericReport report)
{
    std::string host = hostOf(pageUrl);
    if (host.empty())
        return {};
    yyjson_doc* resources = cosmeticResources(pageUrl);
    if (!resources)
        return {};
    std::string injected = jsonString(yyjson_doc_get_root(resources), "injected_script");
    yyjson_doc_free(resources);
    if (injected.empty())
        return {};

    if (topFrameOnly && g_scriptletPages++ < kLoggedBlocks)
        note("page %s: uBlock Origin scriptlets, %zu bytes", shorten(pageUrl).c_str(), injected.size());

    // Once per document (a property whose name is random per run), only in a
    // document from the host the scriptlets were chosen for.
    static const std::string key = [] {
        std::random_device random;
        char buffer[32];
        snprintf(buffer, sizeof(buffer), "__orion_%08x%08x", random(), random());
        return std::string(buffer);
    }();
    std::string script = "(function () {\n";
    script += "if (location.hostname !== " + jsString(host) + ") return;\n";
    if (topFrameOnly)
        script += "if (window.top !== window) return;\n";
    script += "if (Object.prototype.hasOwnProperty.call(window, " + jsString(key) + ")) return;\n";
    script += "Object.defineProperty(window, " + jsString(key) + ", { value: true });\n";
    // Did page scripts run before this one (too late for some scriptlets)?
    script += "var late = false; try { late = document.scripts.length > 0; } catch (e) {}\n";
    // uBlock Origin's own wrapper provides scriptletGlobals; without it the
    // first scriptlet to call safeSelf() throws.
    script += "const scriptletGlobals = {};\n";
    script += injected;
    if (report == GenericReport::ConsoleMessage)
        script += "\nconsole.log('__ORION_MSG__:adblockScriptlets:' + (late ? 'late ' : 'early ') + location.href);";
    else
        script += "\nreturn late ? 'late' : 'early';";
    script += "\n})();\n";
    return script;
}

void logMessage(const std::string& message)
{
    static std::atomic<long> logged { 0 };
    if (logged++ < kLoggedBlocks * 2)
        note("%s", shorten(message).c_str());
}

std::string cosmeticScript(const std::string& pageUrl, bool isMainFrame, GenericReport report)
{
    yyjson_doc* resources = cosmeticResources(pageUrl);
    if (!resources)
        return {};
    yyjson_val* root = yyjson_doc_get_root(resources);

    yyjson_val* selectors = yyjson_obj_get(root, "hide_selectors");
    std::string css = hideCss(selectors);
    bool collectGeneric = isMainFrame && !yyjson_get_bool(yyjson_obj_get(root, "generichide"));
    if (isMainFrame && g_cosmeticPages++ < kLoggedBlocks)
        note("page %s: %zu site-specific hiding rule(s)", shorten(pageUrl).c_str(), yyjson_arr_size(selectors));
    std::string exceptions = "[]";
    if (yyjson_val* value = yyjson_obj_get(root, "exceptions"); yyjson_is_arr(value)) {
        std::string written = writeJson(value);
        if (!written.empty())
            exceptions = written;
    }
    yyjson_doc_free(resources);
    if (css.empty() && !collectGeneric)
        return {};

    std::string script = "(function () {\nif (window.__orionAdblock) return;\nwindow.__orionAdblock = true;\n";
    script += kAddStyleJs;
    if (!css.empty())
        script += "whenReady(function () { add(" + jsString(css) + "); });\n";
    if (collectGeneric) {
        script += "var exceptions = " + exceptions + ";\n";
        if (report == GenericReport::ConsoleMessage)
            script += "var report = function (json) { console.log('__ORION_MSG__:adblockGeneric:' + json); };\n";
        else
            script += "var report = function (json) { var css = __orionAdblockGeneric(json); if (css) add(css); };\n";
        script += kCollectJs;
    }
    script += "})();\n";
    return script;
}

std::string genericHideCss(const std::string& requestJson)
{
    if (!g_enabled)
        return {};
    EnginePtr engine = currentEngine();
    if (!engine)
        return {};
    char* json = orion_adblock_hidden_class_id_selectors(engine.get(), requestJson.c_str());
    if (!json)
        return {};
    yyjson_doc* doc = yyjson_read(json, strlen(json), 0);
    orion_adblock_string_free(json);
    std::string css = doc ? hideCss(yyjson_doc_get_root(doc)) : std::string();
    yyjson_doc_free(doc);
    return css;
}

std::string genericHideScript(const std::string& requestJson)
{
    std::string css = genericHideCss(requestJson);
    if (css.empty())
        return {};
    return "(function () { var s = document.createElement('style'); s.setAttribute('data-orion-adblock', '');"
           " s.textContent = " + jsString(css) + "; (document.head || document.documentElement).appendChild(s); })();\n";
}

} // namespace orion::adblock
