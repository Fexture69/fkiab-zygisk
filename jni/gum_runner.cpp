#include "gum_runner.h"

#include "frida-gumjs.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <string>
#include <vector>
#include <fstream>
#include <algorithm>

#include "log.h"
#include "js_stack_config.h"
#include "json_util.h"
#include "remapper.h"
#include "util.h"
#include "java_bridge.h"
#include "billing.h"
#include "project_paths.h"

// Compiled scripts are shipped by build.ps1 (out/module/scripts -> the module's
// bundled dir) and installed by install.sh into project_paths().bundled. The
// user's own scripts live side by side in project_paths().user and are composed
// after the bundled one. No embedded fallback: if bundled global.js is absent
// the JS script is skipped, but the module stays fully active (hooks/injection/
// LSPlant/dexkit all still run).

#include <atomic>

extern "C" const char *jb_exportsJson(void);

struct JSRuntime;
struct JSContext;
extern "C" {
void _frida_JS_SetMaxStackSize(JSRuntime *rt, size_t stack_size);
JSContext *_frida_JS_NewContext(JSRuntime *rt);
void *_frida_g_system_thread_new(void *proxy, unsigned long stack_size,
                                 const char *name, void *func, void *data,
                                 GError **error);
}

using JsNewContextFn = JSContext *(*)(JSRuntime *);
using GSystemThreadNewFn = void *(*)(void *, unsigned long, const char *,
                                     void *, void *, GError **);

static JsNewContextFn g_orig_js_new_context = nullptr;
static GSystemThreadNewFn g_orig_g_system_thread_new = nullptr;
static std::atomic<size_t> g_effective_js_stack_size{0};

static JSContext *hook_js_new_context(JSRuntime *rt) {
    // Never swallow context creation: if the trampoline is missing (replace
    // failed, or ran for the wrong symbol) fall back to the direct call rather
    // than returning nullptr and leaving the script engine without a context.
    if (g_orig_js_new_context == nullptr) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) {
            flog("qjs stack: no trampoline for JS_NewContext; calling direct\n");
            LOGW("qjs stack: no trampoline for JS_NewContext; calling direct");
        }
        return _frida_JS_NewContext(rt);
    }
    JSContext *ctx = g_orig_js_new_context(rt);
    if (ctx != nullptr && rt != nullptr) {
        size_t applied = fkiab::apply_js_stack_limit(rt, [](void *r, size_t lim) {
            _frida_JS_SetMaxStackSize(static_cast<JSRuntime *>(r), lim);
        });
        g_effective_js_stack_size.store(applied, std::memory_order_release);
        // Report the value actually applied, not the configured constant.
        flog("qjs stack limit set: rt=%p max_stack=%zu bytes\n", (void *)rt, applied);
    }
    return ctx;
}

static void *hook_g_system_thread_new(void *proxy, unsigned long stack_size,
                                      const char *name, void *func, void *data,
                                      GError **error) {
    stack_size = static_cast<unsigned long>(
        fkiab::effective_native_stack_size(static_cast<size_t>(stack_size)));
    // Same rule as above: a missing trampoline must still create the thread.
    if (g_orig_g_system_thread_new == nullptr) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) {
            flog("qjs stack: no trampoline for g_system_thread_new; calling direct\n");
            LOGW("qjs stack: no trampoline for g_system_thread_new; calling direct");
        }
        return _frida_g_system_thread_new(proxy, stack_size, name, func, data, error);
    }
    return g_orig_g_system_thread_new(proxy, stack_size, name, func, data, error);
}

static void install_qjs_stack_hooks() {
    static std::atomic<bool> installed{false};
    if (installed.exchange(true)) return;

    GumInterceptor *ic = gum_interceptor_obtain();
    if (ic == nullptr) {
        flog("qjs stack hooks: interceptor unavailable\n");
        return;
    }

    gum_interceptor_begin_transaction(ic);
    GumReplaceReturn rc_ctx = gum_interceptor_replace(
        ic,
        (gpointer)&_frida_JS_NewContext,
        (gpointer)&hook_js_new_context,
        (gpointer *)&g_orig_js_new_context,
        nullptr);
    GumReplaceReturn rc_thr = gum_interceptor_replace(
        ic,
        (gpointer)&_frida_g_system_thread_new,
        (gpointer)&hook_g_system_thread_new,
        (gpointer *)&g_orig_g_system_thread_new,
        nullptr);
    gum_interceptor_end_transaction(ic);
    g_object_unref(ic);

    if (rc_ctx != GUM_REPLACE_OK || rc_thr != GUM_REPLACE_OK) {
        flog("qjs stack hooks partial: ctx=%d thr=%d\n", (int)rc_ctx, (int)rc_thr);
        LOGW("qjs stack hooks partial: ctx=%d thr=%d", (int)rc_ctx, (int)rc_thr);
    }

    // A replace can report OK yet leave the trampoline null, and a failed
    // replace can leave the other hook live. Either state is worse than not
    // hooking at all: the JS stack limit would be silently inert while the log
    // still looks healthy. Require both trampolines, or undo everything.
    if (g_orig_js_new_context == nullptr || g_orig_g_system_thread_new == nullptr) {
        flog("qjs stack hooks: trampoline missing (ctx=%p thr=%p); reverting\n",
             (void *)g_orig_js_new_context, (void *)g_orig_g_system_thread_new);
        LOGW("qjs stack hooks: trampoline missing (ctx=%p thr=%p); reverting",
             (void *)g_orig_js_new_context, (void *)g_orig_g_system_thread_new);

        GumInterceptor *undo = gum_interceptor_obtain();
        if (undo != nullptr) {
            gum_interceptor_begin_transaction(undo);
            if (g_orig_js_new_context != nullptr && rc_ctx == GUM_REPLACE_OK) {
                gum_interceptor_revert(undo, (gpointer)&_frida_JS_NewContext);
            }
            if (g_orig_g_system_thread_new != nullptr && rc_thr == GUM_REPLACE_OK) {
                gum_interceptor_revert(undo, (gpointer)&_frida_g_system_thread_new);
            }
            gum_interceptor_end_transaction(undo);
            g_object_unref(undo);
        }
        g_orig_js_new_context = nullptr;
        g_orig_g_system_thread_new = nullptr;
        g_effective_js_stack_size.store(0, std::memory_order_release);
        LOGW("qjs stack hooks NOT installed; QuickJS keeps its 256 KiB default");
    }
}

static std::string g_package;
void gum_set_package(const char *pkg) { g_package = pkg ? pkg : ""; }

static std::atomic<bool> g_sanitize_stop_cloaking{false};

// Step-3 latch: global.js ends with send("ready"); the oncreate cb waits
// on this (up to 3s) before releasing the original callApplicationOnCreate.
static std::atomic<bool> g_js_ready{false};

// Step-2 ownership: 0 = none, 1 = oncreate cb, 2 = worker. The cb claims
// first (it fires before app onCreate); the worker waits for that claim and
// only runs gum itself as a fallback if the cb never came.
static std::atomic<int> g_gum_owner{0};

static void on_message(const gchar *message, GBytes *data, gpointer user_data) {
    (void)data;
    (void)user_data;

    JsonParser *parser = json_parser_new();
    JsonObject *root = nullptr;
    const gchar *type = nullptr;

    if (json_parser_load_from_data(parser, message, -1, nullptr)) {
        root = json_node_get_object(json_parser_get_root(parser));
        type = json_object_get_string_member(root, "type");
    }

    if (type != nullptr && strcmp(type, "log") == 0) {
        const gchar *log_message = json_object_get_string_member(root, "payload");
        const gchar *level = json_object_has_member(root, "level")
            ? json_object_get_string_member(root, "level")
            : nullptr;
        // console output always carries the JS tag, in debug and release alike.
        if (level != nullptr &&
            (strcmp(level, "error") == 0 || strcmp(level, "warning") == 0)) {
            flog_js_error("%s", log_message ? log_message : "");
        } else {
            flog_js("%s", log_message ? log_message : "");
        }
    } else if (type != nullptr && strcmp(type, "send") == 0) {
        const gchar *payload = json_object_get_string_member(root, "payload");
        flog("send: %s\n", payload);
        if (payload != nullptr && strcmp(payload, "ready") == 0) {
            g_js_ready.store(true, std::memory_order_relaxed);
        }
    } else if (type != nullptr && strcmp(type, "error") == 0) {
        // Uncaught script exception -- always visible, release included.
        const gchar *desc = json_object_has_member(root, "description")
            ? json_object_get_string_member(root, "description")
            : nullptr;
        flog_js_error("%s", desc ? desc : message);
    } else {
        flog("msg: %s\n", message);
    }

    g_object_unref(parser);
}

static bool read_file_limited(const char *path, std::string &out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    char buf[8192];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        out.append(buf, (size_t)n);
        if (out.size() > (8u << 20)) break;
    }
    close(fd);
    return !out.empty();
}

static void replace_all(std::string &s, const std::string &from, const std::string &to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

// A name listed in one of the disabled files switches that script off.
// Absent file = nothing disabled.
static bool script_disabled(const std::string &list_path, const std::string &name) {
    std::vector<std::string> names;
    if (!read_name_list(list_path, names)) {
        return false;
    }
    return std::find(names.begin(), names.end(), name) != names.end();
}

static bool needs_il2cpp(const std::string &app_js,
                         const std::string &user_js,
                         const std::string &every_js) {
    auto mentions_il2cpp = [](const std::string &s) {
        return s.find("Il2Cpp") != std::string::npos ||
               s.find("libil2cpp.so") != std::string::npos;
    };
    if (mentions_il2cpp(app_js) || mentions_il2cpp(user_js) || mentions_il2cpp(every_js)) {
        return true;
    }
    std::string maps;
    if (read_file_limited("/proc/self/maps", maps) &&
        maps.find("libil2cpp.so") != std::string::npos) {
        return true;
    }
    return false;
}

// Load bundled global.js and compose the per-package scripts into
// __FKIAB_SCRIPTS (with legacy marker fallback for older global.js builds):
//   il2cpp <- bundled/il2cpp.js (loaded only when needs_il2cpp() && not disabled)
//   app    <- bundled/<package>.js (empty if absent/disabled)
//   user   <- user/<package>.js (empty if absent/disabled)
//   every  <- user/<user_script>.js (runs for EVERY allowlisted app, after user)
// Returns "" if the JS layer is off: bundled global.js missing (kill switch) or
// 'global' listed in bundled/disabled.txt -> caller skips the script (no QJS/
// gum init; module-level hooks stay active).
static std::string load_script_source() {
    const std::string global_js = project_paths().bundled + "/global.js";
    std::string source;
    if (!read_file_limited(global_js.c_str(), source)) {
        flog("missing %s -- gum not started\n", global_js.c_str());
        return "";
    }
    if (script_disabled(project_paths().disabled_bundled, "global")) {
        flog("global script switched off in %s -- gum not started\n",
             project_paths().disabled_bundled.c_str());
        return "";
    }

    std::string app_js;
    std::string user_js;
    std::string every_js;
    bool has_app = false;
    if (!script_disabled(project_paths().disabled_bundled, g_package)) {
        has_app = read_file_limited((project_paths().bundled + "/" + g_package + ".js").c_str(), app_js);
    } else {
        flog("bundled script for %s switched off\n", g_package.c_str());
    }
    if (!script_disabled(project_paths().disabled_user, g_package)) {
        read_file_limited((project_paths().user + "/" + g_package + ".js").c_str(), user_js);
    } else {
        flog("user script for %s switched off\n", g_package.c_str());
    }

    // the catch-all user script runs for every allowlisted app, after the app's
    // own user script; it is switched off by its own name in user/disabled.txt
    bool has_every = false;
    if (!script_disabled(project_paths().disabled_user, project_paths().user_script_name)) {
        has_every = read_file_limited(project_paths().user_script_js.c_str(), every_js);
    } else {
        flog("catch-all user script switched off\n");
    }

    std::string il2cpp_js;
    bool has_il2cpp = false;
    if (needs_il2cpp(app_js, user_js, every_js)) {
        if (script_disabled(project_paths().disabled_bundled, "il2cpp")) {
            flog("il2cpp skipped (disabled in %s)\n", project_paths().disabled_bundled.c_str());
        } else {
            has_il2cpp = read_file_limited((project_paths().bundled + "/il2cpp.js").c_str(), il2cpp_js);
            if (has_il2cpp) {
                flog("il2cpp loaded (%zu bytes)\n", il2cpp_js.size());
            } else {
                flog("il2cpp skipped (missing %s/il2cpp.js)\n", project_paths().bundled.c_str());
            }
        }
    } else {
        flog("il2cpp skipped (not needed)\n");
    }

    flog("compose global=%zu app=%s(%s,%zu) user=%zu every=%s,%zu il2cpp=%s(%zu)\n",
         source.size(), g_package.c_str(), has_app ? "hit" : "miss", app_js.size(),
         user_js.size(), has_every ? "hit" : "miss", every_js.size(),
         has_il2cpp ? "loaded" : "skipped", il2cpp_js.size());

    // Prefer structured JSON prelude (__FKIAB_SCRIPTS) so each script is
    // compiled and executed in isolation by global.js — a syntax error in a
    // user script can never prevent global.js or bundled scripts from running,
    // and scripts containing marker names are never corrupted. Fall back to
    // legacy marker substitution only if an older global.js is deployed.
    if (source.find("__FKIAB_SCRIPTS") != std::string::npos) {
        std::string prelude = "var __FKIAB_SCRIPTS = {\"il2cpp\":";
        prelude += fkiab::json_escape_string(il2cpp_js.data(), il2cpp_js.size());
        prelude += ",\"app\":";
        prelude += fkiab::json_escape_string(app_js.data(), app_js.size());
        prelude += ",\"user\":";
        prelude += fkiab::json_escape_string(user_js.data(), user_js.size());
        prelude += ",\"every\":";
        prelude += fkiab::json_escape_string(every_js.data(), every_js.size());
        prelude += "};\n";
        return prelude + source;
    }

    if (!user_js.empty() && !every_js.empty()) {
        user_js += "\n";
    }
    user_js += every_js;
    replace_all(source, "APP_SCRIPT_GOES_HERE", app_js);
    replace_all(source, "USER_SCRIPT_GOES_HERE", user_js);
    return source;
}

static void gum_run_sync_impl() {
    // Load/compose first. An absent global.js skips ONLY the JS script
    // layer (gum/QJS init, script load, ready latch, message pump).
    // Everything else -- java_bridge, helper, dexkit chain, billing --
    // initializes either way.
    std::string source = load_script_source();

    // Java-side init: always. JB_init captures the app ClassLoader chain
    // and sets up the helper (qzx.hlp.*) used by billing and by the
    // payload's Java.use() calls.
    typedef jint (*GetCreatedVMsFn)(JavaVM **, jsize, jsize *);
    GetCreatedVMsFn get_vms = (GetCreatedVMsFn)gj_sym("libart.so",
        "JNI_GetCreatedJavaVMs");
    JavaVM *vm = nullptr;
    jsize n = 0;
    JNIEnv *genv = nullptr;
    bool jb_ok = false;
    if (get_vms && get_vms(&vm, 1, &n) == JNI_OK && vm && n > 0) {
        JNIEnv *env = nullptr;
        vm->GetEnv((void **)&env, JNI_VERSION_1_6);
        if (!env) vm->AttachCurrentThread(&env, nullptr);
        if (env) {
            genv = env;
            flog("initializing java_bridge for %s\n", g_package.c_str());
            if (!JB_init(env)) {
                flog("JB_init failed\n");
            } else {
                jb_ok = true;
                flog("java_bridge ready (hooks installed by JS payload)\n");
            }
        }
    } else {
        flog("JNI_GetCreatedJavaVMs failed n=%d vm=%p\n", (int)n, vm);
    }

    // Billing hands off to the helper dex (qzx.hlp.IabModule). Independent
    // of the JS payload: when global.js is absent this path runs billing
    // and returns without touching gum/QJS; when a script loads, billing
    // runs after script load (below) so the JS hooks claim their
    // java_bridge slots first.
    if (source.empty()) {
        if (jb_ok && genv) {
            flog("billing_init begin (no script)\n");
            if (!billing_init(genv)) flog("billing_init failed\n");
        }
        // No script: skip gum/QJS entirely. No backend, no ready latch
        // (nothing can send("ready")), no pump thread -- zero waiting.
        g_sanitize_stop_cloaking.store(true, std::memory_order_release);
        return;
    }

    flog("gum_init_embedded begin\n");
    gum_init_embedded();
    flog("gum_init_embedded done\n");

    install_qjs_stack_hooks();

    flog("obtain_qjs begin\n");
    GumScriptBackend *backend = gum_script_backend_obtain_qjs();
    flog("obtain_qjs done backend=%p\n", backend);
    if (backend == nullptr) {
        flog("no gumjs backend\n");
        return;
    }

    // Zygisk's special loader does not register our .so in the linker's
    // module list, so Module.getExportByName / Process.enumerateModules
    // cannot find the jb_* exports. Prepend a raw address table.
    const char *exports = jb_exportsJson();
    if (exports && exports[0] == '{') {
        std::string prelude = "var __JB_ADDR = ";
        prelude += exports;
        prelude += ";\n";
        source = prelude + source;
    }

    GError *error = nullptr;
    GumScript *script = gum_script_backend_create_sync(backend, "gj", source.c_str(),
                                                       nullptr, nullptr, &error);
    if (script == nullptr) {
        flog("create_sync failed: %s\n", error ? error->message : "?");
        if (error) g_error_free(error);
        return;
    }

    size_t effective_stack = g_effective_js_stack_size.load(std::memory_order_acquire);
    if (effective_stack >= fkiab::kJsMaxStackSize) {
        flog("qjs stack limit ACTIVE: max_stack=%zu bytes (configured=%zu, worker_stack=%zu)\n",
             effective_stack, fkiab::kJsMaxStackSize, fkiab::kNativeWorkerStackSize);
        LOGI("qjs stack limit ACTIVE: max_stack=%zu bytes (configured=%zu, worker_stack=%zu)",
             effective_stack, fkiab::kJsMaxStackSize, fkiab::kNativeWorkerStackSize);
    } else {
        // Degraded: hooks may be installed on another runtime, or the
        // interceptor did not fire before this script was created. Say so
        // plainly instead of printing a zero that reads like success.
        flog("qjs stack limit NOT applied (max_stack=%zu, configured=%zu); QuickJS keeps its 256 KiB default\n",
             effective_stack, fkiab::kJsMaxStackSize);
        LOGW("qjs stack limit NOT applied (max_stack=%zu, configured=%zu); QuickJS keeps its 256 KiB default",
             effective_stack, fkiab::kJsMaxStackSize);
    }

    gum_script_set_message_handler(script, on_message, nullptr, nullptr);

    gum_script_load_sync(script, nullptr);

    flog("script loaded\n");

    // Second chance: if the context was created lazily on load, the counter was
    // still zero at the check above. Re-read now that the script has run.
    {
        size_t after_load = g_effective_js_stack_size.load(std::memory_order_acquire);
        if (after_load >= fkiab::kJsMaxStackSize && effective_stack < fkiab::kJsMaxStackSize) {
            flog("qjs stack limit ACTIVE (applied at load): max_stack=%zu bytes\n", after_load);
            LOGI("qjs stack limit ACTIVE (applied at load): max_stack=%zu bytes", after_load);
        } else if (after_load == 0) {
            flog("qjs stack limit confirmed NOT applied after load; rules out a lazy context\n");
            LOGW("qjs stack limit confirmed NOT applied after load; rules out a lazy context");
        }
    }

    // ServiceConnection scan + hooks — after payload load so the JS hooks
    // claim their java_bridge slots first.
    if (jb_ok && genv) {
        flog("billing_init begin\n");
        if (!billing_init(genv)) flog("billing_init failed\n");
    }

    g_sanitize_stop_cloaking.store(true, std::memory_order_release);

    GMainContext *ctx = g_main_context_get_thread_default();
    if (ctx == nullptr) ctx = g_main_context_default();
    g_main_context_ref(ctx);

    // Step-3 latch: wait briefly (up to 1.5s) for send("ready") from global.js,
    // dispatching messages while waiting. Timeout proceeds anyway -- when
    // called from the oncreate cb this is the app's main thread and must
    // never hang (ANR).
    gint64 t0 = g_get_monotonic_time();
    while (!g_js_ready.load(std::memory_order_relaxed) &&
           g_get_monotonic_time() - t0 < 1500 * (G_USEC_PER_SEC / 1000)) {
        if (g_main_context_pending(ctx)) g_main_context_iteration(ctx, FALSE);
        g_usleep(5000);
    }
    gint64 waited_ms = (g_get_monotonic_time() - t0) / 1000;
    if (g_js_ready.load(std::memory_order_relaxed)) {
        flog("js ready latch OK (%lld ms)\n", (long long)waited_ms);
        LOGI("js ready latch OK (%lld ms)", (long long)waited_ms);
    } else {
        flog("js ready TIMEOUT after %lld ms -- releasing\n",
             (long long)waited_ms);
        LOGW("js ready TIMEOUT after %lld ms -- releasing", (long long)waited_ms);
    }

    for (int i = 0; i < 32; i++) {
        if (!g_main_context_pending(ctx)) break;
        g_main_context_iteration(ctx, FALSE);
    }
    flog("main context pumped\n");

    pthread_t pump;
    pthread_attr_t pump_attr;
    bool pump_attr_ok = (pthread_attr_init(&pump_attr) == 0);
    if (pump_attr_ok) {
        pthread_attr_setstacksize(&pump_attr, fkiab::kNativeWorkerStackSize);
    }
    int pump_rc = pthread_create(&pump, pump_attr_ok ? &pump_attr : nullptr, [](void *arg) -> void * {
        GMainContext *c = (GMainContext *)arg;
        for (;;) {
            g_main_context_iteration(c, TRUE);
        }
        return nullptr;
    }, ctx);
    if (pump_attr_ok) {
        pthread_attr_destroy(&pump_attr);
    }
    if (pump_rc == 0) {
        pthread_detach(pump);
    } else {
        flog("pump pthread_create failed\n");
        LOGW("pump pthread_create failed");
        g_main_context_unref(ctx);
    }
}

// Worker entry. The oncreate cb claims gum ownership when it fires (~+300ms,
// before app onCreate); wait briefly for that claim so gum runs on the RIGHT
// side of the boot chain. If the cb never comes (hook did not fire), take
// ownership and run as fallback (features work, boot ordering lost).
void gum_run_sync() {
    for (int i = 0; i < 100 && g_gum_owner.load(std::memory_order_relaxed) == 0;
         i++) {
        usleep(50 * 1000);  // up to 5s for the cb to claim
    }
    int exp = 0;
    if (!g_gum_owner.compare_exchange_strong(exp, 2)) {
        flog("gum_run_sync(worker): owned by oncreate cb (owner=%d) -- cb ran gum\n",
             exp);
        return;
    }
    g_js_ready.store(false, std::memory_order_relaxed);
    gum_run_sync_impl();
}

// oncreate cb entry (app main thread, inside callApplicationOnCreate).
// Priority claim: if the worker somehow got there first, do nothing (the
// worker is already running gum) -- just log it.
void gum_run_sync_oncreate() {
    int exp = 0;
    if (!g_gum_owner.compare_exchange_strong(exp, 1)) {
        flog("gum(oncreate): owner=%d already -- not running\n", exp);
        LOGW("gum(oncreate): skipped (owner=%d)", exp);
        return;
    }
    flog("gum(oncreate): claimed -- running gum before app onCreate\n");
    g_js_ready.store(false, std::memory_order_relaxed);
    gum_run_sync_impl();
}

// Only rename Frida/Gum-specific thread names; avoid generic names like
// gmain/gdbus/v8:* that unrelated app libraries or WebView may own.
static const char *const kBadComms[] = {
    "gum-js-loop", "gum-js-e", "gum-js-worker",
    "pool-frida", "frida-agent",
    nullptr
};

static void dump_comms(const char *tag) {
    DIR *d = opendir("/proc/self/task");
    if (!d) return;
    flog("comms %s:\n", tag);
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        char p[64];
        snprintf(p, sizeof(p), "/proc/self/task/%s/comm", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        char c[32] = {0};
        int n = (int)read(fd, c, sizeof(c) - 1);
        close(fd);
        if (n > 0) {
            if (c[n - 1] == '\n') c[n - 1] = 0;
            flog("  tid=%s comm=%s\n", e->d_name, c);
        }
    }
    closedir(d);
}

static int rename_bad_comms() {
    int renamed = 0;
    DIR *d = opendir("/proc/self/task");
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        char p[64];
        snprintf(p, sizeof(p), "/proc/self/task/%s/comm", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        char c[32] = {0};
        int n = (int)read(fd, c, sizeof(c) - 1);
        close(fd);
        if (n <= 0) continue;
        if (c[n - 1] == '\n') c[n - 1] = 0;

        bool bad = false;
        for (int i = 0; kBadComms[i]; i++) {
            if (strcmp(c, kBadComms[i]) == 0) {
                bad = true;
                break;
            }
        }
        if (!bad) continue;

        static int counter = 0;
        char nn[16];
        snprintf(nn, sizeof(nn), "pool-%d", 2 + (counter++ % 7));

        fd = open(p, O_WRONLY | O_TRUNC);
        if (fd < 0) continue;
        write(fd, nn, strlen(nn));
        close(fd);
        flog("renamed tid=%s %s -> %s\n", e->d_name, c, nn);
        renamed++;
    }
    closedir(d);
    return renamed;
}

static void *sanitizer_thread(void *) {
    prctl(PR_SET_NAME, "pool-1", 0, 0, 0);

    int post_stop_passes = 0;
    for (int pass = 1; pass <= 40; pass++) {
        if (pass <= 3) {
            char tag[16];
            snprintf(tag, sizeof(tag), "p%d", pass);
            dump_comms(tag);
        }
        rename_bad_comms();
        if (g_sanitize_stop_cloaking.load(std::memory_order_acquire)) {
            // Gum init has finished: do a few brief trailing sweeps for any
            // late-spawned gum threads, then exit instead of polling for minutes.
            if (++post_stop_passes >= 5) break;
        }
        usleep(300000);
    }
    return nullptr;
}

void gum_start_thread_sanitizer() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    pthread_t t;
    if (pthread_create(&t, nullptr, sanitizer_thread, nullptr) == 0) {
        pthread_detach(t);
    } else {
        LOGI("sanitizer pthread_create failed");
    }
}
