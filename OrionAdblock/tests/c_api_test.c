// Smoke test of the C API: build, check requests, cosmetic resources,
// serialize and restore. Run by tests/run_c_test.sh.

#include "orion_adblock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

static bool blocked(const OrionAdblockEngine* engine, const char* url, const char* source, const char* type)
{
    OrionAdblockCheckResult result;
    bool ok = orion_adblock_check_request(engine, url, source, type, &result);
    CHECK(ok);
    orion_adblock_string_free(result.redirect);
    orion_adblock_string_free(result.rewritten_url);
    return result.blocked;
}

static void check_engine(const OrionAdblockEngine* engine)
{
    CHECK(blocked(engine, "https://ads.example.com/banner.js", "https://news.example.org/", "script"));
    CHECK(blocked(engine, "https://cdn.example.net/track/pixel.gif", "https://news.example.org/", "image"));
    CHECK(!blocked(engine, "https://cdn.example.net/app.js", "https://news.example.org/", "script"));
    // Exception rule.
    CHECK(!blocked(engine, "https://ads.example.com/allowed.js", "https://news.example.org/", "script"));
    // $third-party: blocked from other sites, allowed on its own.
    CHECK(blocked(engine, "https://tracker.example.io/t.js", "https://news.example.org/", "script"));
    CHECK(!blocked(engine, "https://tracker.example.io/t.js", "https://tracker.example.io/", "script"));

    char* cosmetic = orion_adblock_url_cosmetic_resources(engine, "https://news.example.org/article");
    CHECK(cosmetic != NULL);
    if (cosmetic) {
        CHECK(strstr(cosmetic, ".sponsored-box") != NULL);
        CHECK(strstr(cosmetic, "\"generichide\":false") != NULL);
        orion_adblock_string_free(cosmetic);
    }

    char* generic = orion_adblock_hidden_class_id_selectors(engine,
        "{\"classes\": [\"ad-banner\", \"content\"], \"ids\": [\"main\"], \"exceptions\": []}");
    CHECK(generic != NULL);
    if (generic) {
        CHECK(strstr(generic, ".ad-banner") != NULL);
        CHECK(strstr(generic, "content") == NULL);
        orion_adblock_string_free(generic);
    }
}

int main(void)
{
    const char* list1 =
        "! Test list\n"
        "||ads.example.com^\n"
        "@@||ads.example.com/allowed.js\n"
        "/track/pixel.gif\n"
        "||tracker.example.io^$third-party\n"
        "news.example.org##.sponsored-box\n";
    const char* list2 = "##.ad-banner\nthis is not a valid rule [[[\n";
    const uint8_t* lists[] = { (const uint8_t*)list1, (const uint8_t*)list2 };
    size_t lengths[] = { strlen(list1), strlen(list2) };

    OrionAdblockEngine* engine = orion_adblock_engine_new(lists, lengths, NULL, 2);
    CHECK(engine != NULL);
    if (!engine)
        return 1;
    check_engine(engine);

    size_t len = 0;
    uint8_t* data = orion_adblock_engine_serialize(engine, &len);
    CHECK(data != NULL && len > 0);
    OrionAdblockEngine* restored = orion_adblock_engine_deserialize(data, len);
    CHECK(restored != NULL);
    if (restored) {
        check_engine(restored);
        orion_adblock_engine_free(restored);
    }
    orion_adblock_bytes_free(data, len);

    // Bad input must not crash.
    CHECK(orion_adblock_engine_deserialize((const uint8_t*)"garbage", 7) == NULL);
    OrionAdblockCheckResult result;
    CHECK(!orion_adblock_check_request(engine, "not a url", "", "script", &result));
    CHECK(!result.blocked);
    CHECK(!orion_adblock_check_request(engine, NULL, NULL, NULL, &result));
    CHECK(orion_adblock_hidden_class_id_selectors(engine, "{not json") == NULL);
    OrionAdblockEngine* empty = orion_adblock_engine_new(NULL, NULL, NULL, 0);
    CHECK(empty != NULL);
    CHECK(!blocked(empty, "https://ads.example.com/banner.js", "https://news.example.org/", "script"));
    orion_adblock_engine_free(empty);

    orion_adblock_engine_free(engine);

    // Scriptlets and redirects come from the embedded uBlock Origin
    // resources; trusted-* scriptlets only from trusted lists.
    const char* trusted =
        "example.com##+js(set-constant, adsEnabled, false)\n"
        "example.org##+js(trusted-set-constant, trustedValue, 1)\n"
        "||ads.example.com/ima3.js$script,redirect=google-ima.js\n";
    const char* untrusted = "example.net##+js(trusted-set-constant, untrustedValue, 1)\n";
    const uint8_t* scriptletLists[] = { (const uint8_t*)trusted, (const uint8_t*)untrusted };
    size_t scriptletLengths[] = { strlen(trusted), strlen(untrusted) };
    uint8_t permissions[] = { ORION_ADBLOCK_PERMISSION_TRUSTED, 0 };
    OrionAdblockEngine* scriptlets = orion_adblock_engine_new(scriptletLists, scriptletLengths, permissions, 2);
    CHECK(scriptlets != NULL);
    if (scriptlets) {
        CHECK(orion_adblock_engine_use_builtin_resources(scriptlets) > 100);
        char* json = orion_adblock_url_cosmetic_resources(scriptlets, "https://example.com/");
        CHECK(json && strstr(json, "setConstant(") != NULL);
        orion_adblock_string_free(json);
        json = orion_adblock_url_cosmetic_resources(scriptlets, "https://example.org/");
        CHECK(json && strstr(json, "trustedSetConstant(") != NULL);
        orion_adblock_string_free(json);
        json = orion_adblock_url_cosmetic_resources(scriptlets, "https://example.net/");
        CHECK(json && strstr(json, "trustedSetConstant(") == NULL);
        orion_adblock_string_free(json);
        OrionAdblockCheckResult redirect;
        CHECK(orion_adblock_check_request(scriptlets, "https://ads.example.com/ima3.js", "https://news.example.org/",
            "script", &redirect));
        CHECK(redirect.redirect && strncmp(redirect.redirect, "data:application/javascript;base64,", 35) == 0);
        orion_adblock_string_free(redirect.redirect);
        orion_adblock_string_free(redirect.rewritten_url);
        orion_adblock_engine_free(scriptlets);
    }

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("all C API checks passed\n");
    return 0;
}
