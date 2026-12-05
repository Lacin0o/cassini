// C API over Brave's adblock-rust, built from OrionAdblock/src/lib.rs.
// Keep the two in step.
//
// An engine is immutable once built and may be used from any thread. Strings
// are UTF-8 and NUL-terminated. Strings and buffers returned by the library
// belong to the caller: free them with orion_adblock_string_free or
// orion_adblock_bytes_free. No function throws or crashes on bad input; they
// return null, false or a cleared result instead.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct OrionAdblockEngine OrionAdblockEngine;

// Lets a list use uBlock Origin's trusted-* scriptlets (permissions below).
#define ORION_ADBLOCK_PERMISSION_TRUSTED 1u

// Builds an engine from `count` filter lists in Adblock Plus / uBlock Origin
// syntax; list i is lengths[i] bytes of UTF-8 (not NUL-terminated). Invalid
// rules are skipped, and so are rules that !#if blocks exclude for Chromium.
// permissions[i] is list i's scriptlet permission mask; null means none for
// every list. Returns null on failure. Parsing large lists takes a while:
// call it off the UI and IO threads.
OrionAdblockEngine* orion_adblock_engine_new(const uint8_t* const* lists, const size_t* lengths,
    const uint8_t* permissions, size_t count);

// Gives the engine uBlock Origin's scriptlets and redirect resources
// (embedded in the library), used by ##+js(...) and $redirect rules. A
// serialized engine does not keep them: call this after
// orion_adblock_engine_new and orion_adblock_engine_deserialize, before
// sharing the engine between threads. Returns the number of resources, or
// -1 on failure.
int32_t orion_adblock_engine_use_builtin_resources(OrionAdblockEngine* engine);

// Restores an engine saved by orion_adblock_engine_serialize of the same
// library version; null if the data is invalid or from another version.
OrionAdblockEngine* orion_adblock_engine_deserialize(const uint8_t* data, size_t len);

// Saves the engine; free with orion_adblock_bytes_free(data, *out_len).
uint8_t* orion_adblock_engine_serialize(const OrionAdblockEngine* engine, size_t* out_len);

void orion_adblock_engine_free(OrionAdblockEngine* engine);

typedef struct OrionAdblockCheckResult {
    // The request should be blocked.
    bool blocked;
    // A $redirect rule supplied a replacement data: URL, or null.
    char* redirect;
    // A $removeparam rule rewrote the URL, or null.
    char* rewritten_url;
} OrionAdblockCheckResult;

// Checks a network request. source_url is the URL of the document that made
// the request (the request URL itself for top-level navigations). request_type
// is one of: document, subdocument, stylesheet, script, image, font, media,
// object, xmlhttprequest, websocket, ping, other. Returns false if the request
// could not be checked (treat as allowed). Free result->redirect and
// result->rewritten_url with orion_adblock_string_free.
bool orion_adblock_check_request(const OrionAdblockEngine* engine, const char* url, const char* source_url,
    const char* request_type, OrionAdblockCheckResult* result);

// Cosmetic resources for a page, as JSON: {"hide_selectors": [...],
// "procedural_actions": [...], "exceptions": [...], "injected_script": "...",
// "generichide": bool}. Null on failure.
char* orion_adblock_url_cosmetic_resources(const OrionAdblockEngine* engine, const char* url);

// Generic hide selectors for classes and ids seen on a page. request_json is
// {"classes": [...], "ids": [...], "exceptions": [...]}, with exceptions from
// orion_adblock_url_cosmetic_resources. Returns a JSON array of selectors, or
// null on failure.
char* orion_adblock_hidden_class_id_selectors(const OrionAdblockEngine* engine, const char* request_json);

void orion_adblock_string_free(char* s);
void orion_adblock_bytes_free(uint8_t* data, size_t len);

#ifdef __cplusplus
}
#endif
