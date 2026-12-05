// The injected bundle that WebKit loads into each web process (this DLL; see
// injectedBundlePath in WebKitBrowserWindow.cpp). It blocks ads and trackers
// with the engine the app process keeps current (adblock.h):
//
// - every request passes willSendRequestForFrame, which cancels or
//   redirects it;
// - when a document's window object is created, before the page's own
//   scripts run, the uBlock Origin scriptlets for the page go into the main
//   world, and the hiding stylesheet with its generic-rule collector into an
//   isolated world, where __orionAdblockGeneric answers the collector.
//
// It replaces WebKit's MiniBrowserInjectedBundle and keeps its one message,
// DumpLayerTree (Develop menu).

#include "pch.h"

#include "adblock.h"

#include <JavaScriptCore/JavaScript.h>
#include <WebKit/WKBundle.h>
#include <WebKit/WKBundleFrame.h>
#include <WebKit/WKBundleFramePrivate.h>
#include <WebKit/WKBundleInitialize.h>
#include <WebKit/WKBundlePage.h>
#include <WebKit/WKBundlePageLoaderClient.h>
#include <WebKit/WKBundlePageResourceLoadClient.h>
#include <WebKit/WKBundleScriptWorld.h>
#include <WebKit/WKString.h>
#include <WebKit/WKType.h>
#include <WebKit/WKURL.h>
#include <WebKit/WKURLRequest.h>

#include <cctype>
#include <filesystem>
#include <unordered_set>

namespace {

std::wstring toWide(WKStringRef string)
{
    if (!string)
        return {};
    std::vector<WKChar> buffer(WKStringGetLength(string));
    size_t length = WKStringGetCharacters(string, buffer.data(), buffer.size());
    return std::wstring(buffer.begin(), buffer.begin() + length);
}

std::string toUTF8(WKStringRef string)
{
    if (!string)
        return {};
    std::string buffer(WKStringGetMaximumUTF8CStringSize(string), '\0');
    size_t length = WKStringGetUTF8CString(string, buffer.data(), buffer.size());
    buffer.resize(length ? length - 1 : 0); // without the terminating NUL
    return buffer;
}

// Takes ownership of url (a Copy* result).
std::string adoptURLString(WKURLRef url)
{
    if (!url)
        return {};
    WKStringRef string = WKURLCopyString(url);
    std::string result = toUTF8(string);
    WKRelease(string);
    WKRelease(url);
    return result;
}

bool isHttp(const std::string& url)
{
    return url.starts_with("http://") || url.starts_with("https://");
}

// adblock-rust's request type, from the URL's file extension: the bundle API
// does not say what a request is for. Requests without a telling extension
// are mostly fetch/XHR calls and beacons.
const char* requestTypeForURL(const std::string& url)
{
    size_t scheme = url.find("://");
    size_t pathStart = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
    if (pathStart == std::string::npos)
        return "xmlhttprequest";
    size_t pathEnd = url.find_first_of("?#", pathStart);
    std::string path = url.substr(pathStart, pathEnd == std::string::npos ? std::string::npos : pathEnd - pathStart);
    size_t dot = path.rfind('.');
    if (dot == std::string::npos || dot < path.rfind('/'))
        return "xmlhttprequest";
    std::string ext;
    for (char c : path.substr(dot + 1))
        ext += static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (ext == "js" || ext == "mjs")
        return "script";
    if (ext == "css")
        return "stylesheet";
    if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "webp" || ext == "avif"
        || ext == "svg" || ext == "ico" || ext == "bmp")
        return "image";
    if (ext == "woff" || ext == "woff2" || ext == "ttf" || ext == "otf" || ext == "eot")
        return "font";
    if (ext == "mp4" || ext == "webm" || ext == "mp3" || ext == "m4a" || ext == "ogg" || ext == "m3u8" || ext == "mpd")
        return "media";
    if (ext == "html" || ext == "htm")
        return "other";
    return "xmlhttprequest";
}

// Resource loads that are a frame's document (didInitiateLoadForResource
// with pageIsProvisionallyLoading); the web process's main thread only.
std::unordered_set<uint64_t> g_documentLoads;

WKBundleScriptWorldRef isolatedWorld()
{
    static WKBundleScriptWorldRef world = WKBundleScriptWorldCreateWorld();
    return world;
}

// Runs script; its completion value if that is a string, else empty.
std::string evaluate(JSGlobalContextRef context, const std::string& script)
{
    if (!context || script.empty())
        return {};
    JSStringRef source = JSStringCreateWithUTF8CString(script.c_str());
    JSValueRef exception = nullptr;
    JSValueRef value = JSEvaluateScript(context, source, nullptr, nullptr, 1, &exception);
    JSStringRelease(source);
    JSValueRef result = exception ? exception : value;
    if (!result || !(exception || JSValueIsString(context, result)))
        return {};
    JSStringRef text = JSValueToStringCopy(context, result, nullptr);
    if (!text)
        return {};
    std::string utf8(JSStringGetMaximumUTF8CStringSize(text), '\0');
    size_t length = JSStringGetUTF8CString(text, utf8.data(), utf8.size());
    utf8.resize(length ? length - 1 : 0);
    JSStringRelease(text);
    return exception ? "exception: " + utf8 : utf8;
}

// __orionAdblockGeneric(json): CSS for the classes and ids the cosmetic
// script reports (adblock.h, GenericReport::NativeFunction), or null.
JSValueRef genericHide(JSContextRef context, JSObjectRef, JSObjectRef, size_t argumentCount,
    const JSValueRef arguments[], JSValueRef* exception)
{
    if (argumentCount < 1)
        return JSValueMakeNull(context);
    JSStringRef json = JSValueToStringCopy(context, arguments[0], exception);
    if (!json)
        return JSValueMakeNull(context);
    std::string request(JSStringGetMaximumUTF8CStringSize(json), '\0');
    size_t length = JSStringGetUTF8CString(json, request.data(), request.size());
    request.resize(length ? length - 1 : 0);
    JSStringRelease(json);

    std::string css = orion::adblock::genericHideCss(request);
    if (css.empty())
        return JSValueMakeNull(context);
    JSStringRef result = JSStringCreateWithUTF8CString(css.c_str());
    JSValueRef value = JSValueMakeString(context, result);
    JSStringRelease(result);
    return value;
}

void installGenericHide(JSGlobalContextRef context)
{
    JSStringRef name = JSStringCreateWithUTF8CString("__orionAdblockGeneric");
    JSObjectRef function = JSObjectMakeFunctionWithCallback(context, name, genericHide);
    JSObjectSetProperty(context, JSContextGetGlobalObject(context), name, function, kJSPropertyAttributeDontEnum, nullptr);
    JSStringRelease(name);
}

void didStartProvisionalLoadForFrame(WKBundlePageRef, WKBundleFrameRef frame, WKTypeRef*, const void*)
{
    // A new page: use an engine the app process saved since.
    if (WKBundleFrameIsMainFrame(frame))
        orion::adblock::reloadEngineIfChanged();
}

void didClearWindowObjectForFrame(WKBundlePageRef, WKBundleFrameRef frame, WKBundleScriptWorldRef world, const void*)
{
    WKBundleScriptWorldRef mainWorld = WKBundleScriptWorldNormalWorld();
    if (world != mainWorld)
        return;
    std::string url = adoptURLString(WKBundleFrameCopyURL(frame));
    if (!isHttp(url))
        return;

    std::string scriptlets = orion::adblock::scriptletScript(url, false, orion::adblock::GenericReport::NativeFunction);
    std::string ran = evaluate(WKBundleFrameGetJavaScriptContextForWorld(frame, mainWorld), scriptlets);
    if (!scriptlets.empty() && WKBundleFrameIsMainFrame(frame))
        orion::adblock::logMessage("scriptlets ran " + (ran.empty() ? std::string("?") : ran) + " " + url);

    std::string cosmetic = orion::adblock::cosmeticScript(url, WKBundleFrameIsMainFrame(frame),
        orion::adblock::GenericReport::NativeFunction);
    if (!cosmetic.empty()) {
        JSGlobalContextRef context = WKBundleFrameGetJavaScriptContextForWorld(frame, isolatedWorld());
        if (context) {
            installGenericHide(context);
            std::string ran = evaluate(context, cosmetic);
            if (ran.starts_with("exception"))
                orion::adblock::logMessage("cosmetic script " + ran);
        }
    }
}

void didInitiateLoadForResource(WKBundlePageRef, WKBundleFrameRef, uint64_t resourceIdentifier, WKURLRequestRef,
    bool pageIsProvisionallyLoading, const void*)
{
    if (pageIsProvisionallyLoading)
        g_documentLoads.insert(resourceIdentifier);
}

WKURLRequestRef willSendRequestForFrame(WKBundlePageRef, WKBundleFrameRef frame, uint64_t resourceIdentifier,
    WKURLRequestRef request, WKURLResponseRef, const void*)
{
    bool isDocument = g_documentLoads.contains(resourceIdentifier);
    // Top-level documents are never blocked.
    if (!(isDocument && WKBundleFrameIsMainFrame(frame))) {
        std::string url = adoptURLString(WKURLRequestCopyURL(request));
        std::string source = adoptURLString(WKURLRequestCopyFirstPartyForCookies(request));
        if (source.empty())
            source = adoptURLString(WKBundleFrameCopyURL(frame));
        std::string redirect;
        if (orion::adblock::shouldBlockRequest(url, source, isDocument ? "subdocument" : requestTypeForURL(url), redirect))
            return nullptr; // cancels the load
        if (!redirect.empty()) {
            WKURLRef redirectURL = WKURLCreateWithUTF8CString(redirect.c_str());
            WKURLRequestRef redirected = WKURLRequestCreateWithWKURL(redirectURL);
            WKRelease(redirectURL);
            return redirected;
        }
    }
    WKRetain(request);
    return request;
}

void didFinishLoadForResource(WKBundlePageRef, WKBundleFrameRef, uint64_t resourceIdentifier, const void*)
{
    g_documentLoads.erase(resourceIdentifier);
}

void didFailLoadForResource(WKBundlePageRef, WKBundleFrameRef, uint64_t resourceIdentifier, WKErrorRef, const void*)
{
    g_documentLoads.erase(resourceIdentifier);
}

void didCreatePage(WKBundleRef, WKBundlePageRef page, const void*)
{
    WKBundlePageLoaderClientV0 loaderClient = { };
    loaderClient.base.version = 0;
    loaderClient.didStartProvisionalLoadForFrame = didStartProvisionalLoadForFrame;
    loaderClient.didClearWindowObjectForFrame = didClearWindowObjectForFrame;
    WKBundlePageSetPageLoaderClient(page, &loaderClient.base);

    WKBundlePageResourceLoadClientV0 resourceClient = { };
    resourceClient.base.version = 0;
    resourceClient.didInitiateLoadForResource = didInitiateLoadForResource;
    resourceClient.willSendRequestForFrame = willSendRequestForFrame;
    resourceClient.didFinishLoadForResource = didFinishLoadForResource;
    resourceClient.didFailLoadForResource = didFailLoadForResource;
    WKBundlePageSetResourceLoadClient(page, &resourceClient.base);
}

void didReceiveMessageToPage(WKBundleRef, WKBundlePageRef page, WKStringRef messageName, WKTypeRef, const void*)
{
    if (WKStringIsEqualToUTF8CString(messageName, "DumpLayerTree")) {
        WKStringRef text = WKBundleFrameCopyLayerTreeAsText(WKBundlePageGetMainFrame(page));
        OutputDebugStringW(toWide(text).c_str());
        WKRelease(text);
    }
}

} // namespace

// initializationUserData: "<adblock data directory>\n<log file>" (see
// WebKitBrowserWindow.cpp).
extern "C" __declspec(dllexport) void WKBundleInitialize(WKBundleRef bundle, WKTypeRef initializationUserData)
{
    if (initializationUserData && WKGetTypeID(initializationUserData) == WKStringGetTypeID()) {
        std::wstring data = toWide(static_cast<WKStringRef>(initializationUserData));
        size_t separator = data.find(L'\n');
        if (separator != std::wstring::npos)
            orion::adblock::startInWebProcess(data.substr(0, separator), data.substr(separator + 1));
    }

    WKBundleClientV1 client = { };
    client.base.version = 1;
    client.didCreatePage = didCreatePage;
    client.didReceiveMessageToPage = didReceiveMessageToPage;
    WKBundleSetClient(bundle, &client.base);
}
