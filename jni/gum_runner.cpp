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

// Load bundled global.js and substitute the composition markers with the
// per-package scripts -- bundled first, the user's own script appended after
// it (one script dir never hides the other):
//   APP_SCRIPT_GOES_HERE  <- bundled/<package>.js (empty if absent/disabled)
//   USER_SCRIPT_GOES_HERE <- user/<package>.js + user/<user_script>.js
//                            (the catch-all user script runs for EVERY allowlisted
//                            app, after that app's own script; empty if absent,
//                            either one empty when switched off)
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
    if (!user_js.empty() && !every_js.empty()) {
        user_js += "\n";
    }
    user_js += every_js;

    flog("compose global=%zu app=%s(%s,%zu) user=%zu every=%s,%zu\n", source.size(),
         g_package.c_str(), has_app ? "hit" : "miss", app_js.size(), user_js.size(),
         has_every ? "hit" : "miss", every_js.size());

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
        g_sanitize_stop_cloaking.store(true, std::memory_order_relaxed);
        return;
    }

    flog("gum_init_embedded begin\n");
    gum_init_embedded();
    flog("gum_init_embedded done\n");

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

    gum_script_set_message_handler(script, on_message, nullptr, nullptr);

    gum_script_load_sync(script, nullptr);

    flog("script loaded\n");

    // ServiceConnection scan + hooks — after payload load so the JS hooks
    // claim their java_bridge slots first.
    if (jb_ok && genv) {
        flog("billing_init begin\n");
        if (!billing_init(genv)) flog("billing_init failed\n");
    }

    g_sanitize_stop_cloaking.store(true, std::memory_order_relaxed);

    GMainContext *ctx = g_main_context_get_thread_default();
    if (ctx == nullptr) ctx = g_main_context_default();
    g_main_context_ref(ctx);

    // Step-3 latch: wait up to 3s for send("ready") from global.js,
    // dispatching messages while waiting. Timeout proceeds anyway -- when
    // called from the oncreate cb this is the app's main thread and must
    // never hang (ANR).
    gint64 t0 = g_get_monotonic_time();
    while (!g_js_ready.load(std::memory_order_relaxed) &&
           g_get_monotonic_time() - t0 < 3 * G_USEC_PER_SEC) {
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
    pthread_create(&pump, nullptr, [](void *arg) -> void * {
        GMainContext *c = (GMainContext *)arg;
        for (;;) {
            g_main_context_iteration(c, TRUE);
        }
        return nullptr;
    }, ctx);
    pthread_detach(pump);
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

static const char *const kBadComms[] = {
    "gum-js-loop", "gum-js-e", "gum-js-worker",
    "gmain", "gdbus", "gdbus-worker",
    "pool-frida", "frida-agent",
    "v8:0", "v8:1", "v8:2", "v8:3", "v8:4",
    "v8_worker", "V8WorkerThread",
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
    prctl(PR_SET_NAME, "sanitizer", 0, 0, 0);

    for (int pass = 1; pass <= 300; pass++) {
        if (pass <= 3) {
            char tag[16];
            snprintf(tag, sizeof(tag), "p%d", pass);
            dump_comms(tag);
        }
        rename_bad_comms();
        if (pass <= 40) {
            usleep(300000);
        } else {
            sleep(2);
        }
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
