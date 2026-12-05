//! C API over Brave's adblock-rust (https://github.com/brave/adblock-rust) for
//! Orion's Blink (CEF) engine. The declarations are in
//! include/orion_adblock.h; keep the two in step.
//!
//! An engine is immutable once built and may be used from any thread. Strings
//! are UTF-8 and NUL-terminated. Every string or buffer returned to C is owned
//! by the caller and freed with orion_adblock_string_free or
//! orion_adblock_bytes_free. No panic crosses into C: a panic returns the
//! function's failure value (null, 0 or false).

use std::collections::HashSet;
use std::ffi::{c_char, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;

use adblock::lists::{FilterSet, ParseOptions};
use adblock::request::Request;
use adblock::resources::{PermissionMask, Resource};
use adblock::Engine;

/// Opaque to C.
pub struct OrionAdblockEngine {
    engine: Engine,
}

fn guard<T>(fallback: T, f: impl FnOnce() -> T) -> T {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or(fallback)
}

/// # Safety
/// `s` is null or a NUL-terminated string.
unsafe fn str_arg<'a>(s: *const c_char) -> Option<&'a str> {
    if s.is_null() {
        return None;
    }
    CStr::from_ptr(s).to_str().ok()
}

/// # Safety
/// `data` points to `len` readable bytes, or `len` is 0.
unsafe fn bytes_arg<'a>(data: *const u8, len: usize) -> &'a [u8] {
    if data.is_null() || len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(data, len)
    }
}

fn to_c_string(s: String) -> *mut c_char {
    // Interior NULs cannot occur in JSON or URLs we produce; drop them if they do.
    let s = if s.contains('\0') { s.replace('\0', "") } else { s };
    CString::new(s).map(CString::into_raw).unwrap_or(ptr::null_mut())
}

/// `!#if` tokens that hold for this engine; all others are false. uBlock
/// Origin and AdGuard lists use them to keep rules for one blocker or browser.
const TRUE_TOKENS: &[&str] = &["env_chromium", "ext_ublock", "cap_user_stylesheet"];

/// Evaluates a `!#if` condition: tokens, `!`, `&&`, `||` and parentheses.
/// A malformed condition is false.
fn eval_condition(expr: &str) -> bool {
    struct Parser<'a> {
        tokens: Vec<&'a str>,
        pos: usize,
    }
    impl<'a> Parser<'a> {
        fn peek(&self) -> Option<&'a str> {
            self.tokens.get(self.pos).copied()
        }
        fn next(&mut self) -> Option<&'a str> {
            let t = self.peek();
            self.pos += 1;
            t
        }
        fn or(&mut self) -> Option<bool> {
            let mut value = self.and()?;
            while self.peek() == Some("||") {
                self.pos += 1;
                value |= self.and()?;
            }
            Some(value)
        }
        fn and(&mut self) -> Option<bool> {
            let mut value = self.unary()?;
            while self.peek() == Some("&&") {
                self.pos += 1;
                value &= self.unary()?;
            }
            Some(value)
        }
        fn unary(&mut self) -> Option<bool> {
            match self.next()? {
                "!" => Some(!self.unary()?),
                "(" => {
                    let value = self.or()?;
                    (self.next()? == ")").then_some(value)
                }
                "&&" | "||" | ")" => None,
                token => Some(TRUE_TOKENS.contains(&token)),
            }
        }
    }

    let mut tokens = Vec::new();
    let mut rest = expr.trim();
    while !rest.is_empty() {
        let len = if rest.starts_with("&&") || rest.starts_with("||") {
            2
        } else if rest.starts_with(['!', '(', ')']) {
            1
        } else {
            rest.find(|c: char| !(c.is_ascii_alphanumeric() || c == '_')).unwrap_or(rest.len())
        };
        if len == 0 {
            return false;
        }
        tokens.push(&rest[..len]);
        rest = rest[len..].trim_start();
    }
    let mut parser = Parser { tokens, pos: 0 };
    match parser.or() {
        Some(value) => parser.pos == parser.tokens.len() && value,
        None => false,
    }
}

/// Drops the rules that `!#if` / `!#else` / `!#endif` blocks exclude for
/// this engine. adblock-rust treats those lines as comments, which would keep
/// both branches.
fn preprocess(text: &str) -> String {
    if !text.contains("!#if") {
        return text.to_owned();
    }
    let mut out = String::with_capacity(text.len());
    // One entry per open block: does this branch's content apply?
    let mut stack: Vec<bool> = Vec::new();
    for line in text.lines() {
        let trimmed = line.trim();
        if let Some(cond) = trimmed.strip_prefix("!#if") {
            if cond.is_empty() || cond.starts_with([' ', '\t', '(', '!']) {
                stack.push(eval_condition(cond));
                continue;
            }
        } else if trimmed == "!#else" {
            if let Some(top) = stack.last_mut() {
                *top = !*top;
            }
            continue;
        } else if trimmed == "!#endif" {
            stack.pop();
            continue;
        }
        if stack.iter().all(|&active| active) {
            out.push_str(line);
            out.push('\n');
        }
    }
    out
}

/// Builds an engine from filter lists in Adblock Plus / uBlock Origin syntax.
/// `lists` holds `count` lists of `lengths[i]` bytes each (UTF-8, newline
/// separated rules; not NUL-terminated). Invalid rules are skipped, and so
/// are rules that `!#if` blocks exclude for this engine. `permissions`, if
/// not null, holds `count` scriptlet permission masks: bit 0
/// (ORION_ADBLOCK_PERMISSION_TRUSTED) lets a list use uBlock Origin's
/// trusted-* scriptlets. Returns null on failure.
///
/// # Safety
/// `lists` and `lengths` point to `count` elements, and so does
/// `permissions` unless it is null; each list points to `lengths[i]`
/// readable bytes.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_engine_new(
    lists: *const *const u8,
    lengths: *const usize,
    permissions: *const u8,
    count: usize,
) -> *mut OrionAdblockEngine {
    guard(ptr::null_mut(), || {
        let mut filter_set = FilterSet::new(false);
        if count > 0 && !lists.is_null() && !lengths.is_null() {
            let lists = std::slice::from_raw_parts(lists, count);
            let lengths = std::slice::from_raw_parts(lengths, count);
            for (i, (&list, &len)) in lists.iter().zip(lengths).enumerate() {
                let text = String::from_utf8_lossy(bytes_arg(list, len));
                let permission = if permissions.is_null() { 0 } else { *permissions.add(i) };
                let options = ParseOptions {
                    permissions: PermissionMask::from_bits(permission),
                    ..ParseOptions::default()
                };
                filter_set.add_filter_list(preprocess(&text), options);
            }
        }
        let engine = Engine::new_with_filter_set(filter_set);
        Box::into_raw(Box::new(OrionAdblockEngine { engine }))
    })
}

/// uBlock Origin's scriptlets and redirect resources (resources/, see
/// tools/generate_resources.mjs), embedded in the library.
const BUILTIN_RESOURCES: &[u8] = include_bytes!("../resources/ubo-resources.json");

/// Gives the engine uBlock Origin's scriptlets and redirect resources, which
/// `##+js(...)` and `$redirect` rules use. Resources are not part of a
/// serialized engine: call this after orion_adblock_engine_new and after
/// orion_adblock_engine_deserialize, before sharing the engine between
/// threads. Returns the number of resources, or -1 on failure.
///
/// # Safety
/// `engine` is a live engine not in use on another thread.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_engine_use_builtin_resources(engine: *mut OrionAdblockEngine) -> i32 {
    guard(-1, || {
        let Some(engine) = engine.as_mut() else {
            return -1;
        };
        match serde_json::from_slice::<Vec<Resource>>(BUILTIN_RESOURCES) {
            Ok(resources) => {
                let count = resources.len() as i32;
                engine.engine.use_resources(resources);
                count
            }
            Err(_) => -1,
        }
    })
}

/// Restores an engine saved with orion_adblock_engine_serialize by the same
/// library version. Returns null if the data is invalid or from another
/// version; rebuild from the lists then.
///
/// # Safety
/// `data` points to `len` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_engine_deserialize(
    data: *const u8,
    len: usize,
) -> *mut OrionAdblockEngine {
    guard(ptr::null_mut(), || {
        let mut engine = Engine::default();
        match engine.deserialize(bytes_arg(data, len)) {
            Ok(()) => Box::into_raw(Box::new(OrionAdblockEngine { engine })),
            Err(_) => ptr::null_mut(),
        }
    })
}

/// Saves the engine, so the next start can skip parsing the lists. Free the
/// result with orion_adblock_bytes_free. Returns null on failure.
///
/// # Safety
/// `engine` is a live engine; `out_len` is writable.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_engine_serialize(
    engine: *const OrionAdblockEngine,
    out_len: *mut usize,
) -> *mut u8 {
    guard(ptr::null_mut(), || {
        if engine.is_null() || out_len.is_null() {
            return ptr::null_mut();
        }
        let bytes = (*engine).engine.serialize().into_boxed_slice();
        *out_len = bytes.len();
        Box::into_raw(bytes) as *mut u8
    })
}

/// # Safety
/// `engine` is null or was returned by this library and not freed yet.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_engine_free(engine: *mut OrionAdblockEngine) {
    if !engine.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(Box::from_raw(engine))));
    }
}

/// Result of orion_adblock_check_request.
#[repr(C)]
pub struct OrionAdblockCheckResult {
    /// The request should be blocked.
    pub blocked: bool,
    /// A $redirect rule supplied a replacement (a data: URL), or null. Free
    /// with orion_adblock_string_free.
    pub redirect: *mut c_char,
    /// A $removeparam rule rewrote the URL, or null. Free with
    /// orion_adblock_string_free.
    pub rewritten_url: *mut c_char,
}

/// Checks a network request. `url` is the request URL, `source_url` the URL
/// of the document that made it (or the request URL for top-level
/// navigations), and `request_type` one of: document, subdocument,
/// stylesheet, script, image, font, media, object, xmlhttprequest, websocket,
/// ping, other. Returns false (and leaves `result` cleared) if the request
/// could not be checked, which callers should treat as "allow".
///
/// # Safety
/// `engine` is a live engine; the strings are NUL-terminated; `result` is
/// writable.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_check_request(
    engine: *const OrionAdblockEngine,
    url: *const c_char,
    source_url: *const c_char,
    request_type: *const c_char,
    result: *mut OrionAdblockCheckResult,
) -> bool {
    if result.is_null() {
        return false;
    }
    *result = OrionAdblockCheckResult {
        blocked: false,
        redirect: ptr::null_mut(),
        rewritten_url: ptr::null_mut(),
    };
    guard(false, || {
        let (Some(url), Some(request_type)) = (str_arg(url), str_arg(request_type)) else {
            return false;
        };
        if engine.is_null() {
            return false;
        }
        let source_url = str_arg(source_url).unwrap_or("");
        let Ok(request) = Request::new(url, source_url, request_type, "get") else {
            return false;
        };
        let checked = (*engine).engine.check_network_request(&request);
        (*result).blocked = checked.should_block();
        if let Some(redirect) = checked.redirect {
            (*result).redirect = to_c_string(redirect);
        }
        if let Some(rewritten) = checked.rewritten_url {
            (*result).rewritten_url = to_c_string(rewritten);
        }
        true
    })
}

/// Cosmetic resources for a page URL, as JSON:
/// {"hide_selectors": [...], "procedural_actions": [...], "exceptions": [...],
///  "injected_script": "...", "generichide": bool}
/// Free with orion_adblock_string_free. Returns null on failure.
///
/// # Safety
/// `engine` is a live engine; `url` is NUL-terminated.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_url_cosmetic_resources(
    engine: *const OrionAdblockEngine,
    url: *const c_char,
) -> *mut c_char {
    guard(ptr::null_mut(), || {
        let Some(url) = str_arg(url) else {
            return ptr::null_mut();
        };
        if engine.is_null() {
            return ptr::null_mut();
        }
        let resources = (*engine).engine.url_cosmetic_resources(url);
        match serde_json::to_string(&resources) {
            Ok(json) => to_c_string(json),
            Err(_) => ptr::null_mut(),
        }
    })
}

/// Generic hide selectors for the classes and ids found on a page.
/// `request_json` is {"classes": [...], "ids": [...], "exceptions": [...]},
/// with `exceptions` from orion_adblock_url_cosmetic_resources. Returns a
/// JSON array of CSS selectors; free with orion_adblock_string_free. Returns
/// null on failure.
///
/// # Safety
/// `engine` is a live engine; `request_json` is NUL-terminated.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_hidden_class_id_selectors(
    engine: *const OrionAdblockEngine,
    request_json: *const c_char,
) -> *mut c_char {
    guard(ptr::null_mut(), || {
        let Some(request_json) = str_arg(request_json) else {
            return ptr::null_mut();
        };
        if engine.is_null() {
            return ptr::null_mut();
        }
        let Ok(request) = serde_json::from_str::<serde_json::Value>(request_json) else {
            return ptr::null_mut();
        };
        let strings = |key: &str| -> Vec<String> {
            request
                .get(key)
                .and_then(|v| v.as_array())
                .map(|a| a.iter().filter_map(|v| v.as_str().map(str::to_owned)).collect())
                .unwrap_or_default()
        };
        let exceptions: HashSet<String> = strings("exceptions").into_iter().collect();
        let selectors =
            (*engine).engine.hidden_class_id_selectors(strings("classes"), strings("ids"), &exceptions);
        match serde_json::to_string(&selectors) {
            Ok(json) => to_c_string(json),
            Err(_) => ptr::null_mut(),
        }
    })
}

/// # Safety
/// `s` is null or a string returned by this library and not freed yet.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_string_free(s: *mut c_char) {
    if !s.is_null() {
        drop(CString::from_raw(s));
    }
}

/// # Safety
/// `data` is null or a buffer returned by orion_adblock_engine_serialize with
/// its length `len`, not freed yet.
#[no_mangle]
pub unsafe extern "C" fn orion_adblock_bytes_free(data: *mut u8, len: usize) {
    if !data.is_null() {
        drop(Box::from_raw(std::slice::from_raw_parts_mut(data, len) as *mut [u8]));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn conditions() {
        assert!(eval_condition(" env_chromium"));
        assert!(!eval_condition(" env_firefox"));
        assert!(eval_condition(" !env_firefox"));
        assert!(eval_condition(" env_firefox || env_chromium"));
        assert!(!eval_condition(" env_chromium && cap_html_filtering"));
        assert!(eval_condition(" (env_firefox || ext_ublock) && !ext_ubol"));
        assert!(eval_condition("(env_chromium)"));
        assert!(!eval_condition(" (env_chromium"));
        assert!(!eval_condition(" env_chromium &&"));
        assert!(!eval_condition(""));
    }

    #[test]
    fn blocks() {
        let text = "a\n!#if env_firefox\nb\n!#else\nc\n!#endif\n!#if !cap_html_filtering\nd\n!#if ext_ubol\ne\n!#endif\n!#endif\n!#include x.txt\nf\n";
        assert_eq!(preprocess(text), "a\nc\nd\n!#include x.txt\nf\n");
    }
}
