#include "java_bridge.h"

#include <dlfcn.h>
#include <unistd.h>
#include <cstdarg>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <lsplant.hpp>
#include <xdl.h>

#include "gum_runner.h"
#include "helper_dex.h"
#include "inject.h"
#include "json_util.h"
#include "log.h"
#include "lsplant_init.h"
#include "project_paths.h"
#include "util.h"

static_assert(kHelperDexLen > 0,
    "helper.dex is empty: run helper/build-dex.ps1 to generate jni/helper_dex.h");

// =====================================================================
// Global state
// =====================================================================

static JavaVM *g_vm = nullptr;
static jobject g_appClassLoader = nullptr;  // global ref
// Helper InMemoryDexClassLoader (parent = dexkit loader → app loader), so
// Class.forName through it resolves app, org.luckypray.dexkit.* and qzx.hlp.*
// classes alike. Set in helper_setup; JB_findClass prefers it when present.
static jobject g_bridgeClassLoader = nullptr;  // global ref
static std::mutex g_mutex;

static constexpr int kMaxHooks = 256;

// Negative returns from the JB_hook*() entry points. bridge.js turns these
// into a readable error message instead of one blanket "hook install failed".
static constexpr int kHookErrTarget = -1;    // bad args, or method/ctor not resolvable
static constexpr int kHookErrNotReady = -2;  // helper or LSPlant runtime unavailable
static constexpr int kHookErrNoSlots = -3;   // slot table exhausted
static constexpr int kHookErrCallback = -4;  // hooker callback method missing/alloc fail
static constexpr int kHookErrAlloc = -5;     // hooker object allocation failed
static constexpr int kHookErrRuntime = -6;   // lsplant::Hook returned no backup

static JNIEnv *get_env();

// Immutable hook state owned by shared_ptr so in-flight callbacks and
// JB_callOriginal() keep JNI global refs alive even if another thread (or the
// hook itself) calls JB_unhook() concurrently.
struct HookEntry {
    std::atomic<int> call_count{0};
    bool is_static = false;
    char ret_type = 'V';
    std::string sig;
    jobject backup = nullptr;  // global reflected Method
    jobject target = nullptr;  // global reflected Method
    JB_HookFn cb = nullptr;
    void *js_fn = nullptr;
    // Java-side callback (set when neither cb nor js_fn is used): the billing
    // logic lives in helper dex, this just forwards the invocation to it.
    jobject cb_obj = nullptr;  // global
    jmethodID cb_mid = nullptr;

    // Publish latch. The slot is visible to onCall from the instant lsplant
    // makes the trampoline live, but entry->backup and Hooker.backup are only
    // known after lsplant::Hook returns. onCall waits here so a hook that
    // fires during installation runs the ORIGINAL instead of falling into
    // Hooker.callback's "backup still null" default (which silently returns
    // null/0 to the app). See mark_install_done / Hooker_onCall.
    //
    // `ready` is atomic with release/acquire so the plain backup/target fields
    // written by mark_install_done are safely published to any thread that
    // observes ready == true.
    std::mutex ready_mutex;
    std::condition_variable ready_cv;
    std::atomic<bool> ready{false};
    std::thread::id installer;

    ~HookEntry() {
        JNIEnv *env = get_env();
        if (!env) return;
        if (backup) env->DeleteGlobalRef(backup);
        if (target) env->DeleteGlobalRef(target);
        if (cb_obj) env->DeleteGlobalRef(cb_obj);
    }
};

struct HookSlot {
    // Both fields guarded by g_mutex.
    std::shared_ptr<HookEntry> entry;
    bool reserved = false;
};

static HookSlot g_slots[kMaxHooks];

static std::shared_ptr<HookEntry> acquire_hook_entry(int hookId) {
    if (hookId < 0 || hookId >= kMaxHooks) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_slots[hookId].entry;
}

// Release anyone waiting on this entry's install latch. Safe to call more than
// once and safe after HookEntry is otherwise complete: it only touches the
// latch fields, which live for as long as the entry does.
static void mark_install_done(const std::shared_ptr<HookEntry> &entry,
                              jobject backup, jobject target) {
    {
        std::lock_guard<std::mutex> lock(entry->ready_mutex);
        if (backup) entry->backup = backup;
        if (target) entry->target = target;
        // Release-store: everything above is visible to a thread that loads
        // ready == true.
        entry->ready.store(true, std::memory_order_release);
    }
    entry->ready_cv.notify_all();
}
// ---- Global ref tracking ----
static std::vector<jobject> g_global_refs;

// ---- Class cache ----
//
// Every resolved class keeps a JNI global ref for the life of the process.
// Deliberately NOT evicted: findClassHandle() in bridge.js caches the jclass
// pointer it was given and reuses it (class-level accessors, hook installs,
// method resolution all take it as a borrowed handle). Freeing an entry here
// would leave those callers holding a dangling ref, i.e. a use-after-free that
// only shows up later. The bound that matters in practice is the set of class
// names a script actually names, which is small; a script that walks generated
// names pays memory, not a crash, and that is the safer failure.
static std::unordered_map<std::string, jclass> g_class_cache;

// java.lang.Class global, held so the cached forName ID stays valid. Resolved
// on the first miss; see resolve_class_uncached.
static jclass g_java_lang_Class = nullptr;
static jmethodID g_class_forName = nullptr;

// ---- Helper runtime state ----
static bool g_helper_ready = false;
static jclass g_hooker_cls = nullptr;      // global
static jobject g_orig_sentinel = nullptr;  // global (Hooker.ORIG)
static jobject g_callback_method = nullptr;  // global reflected Hooker.callback
static jmethodID g_hooker_ctor = nullptr;
static jfieldID g_hooker_backup_fid = nullptr;
static jfieldID g_hooker_id_fid = nullptr;
static jfieldID g_hooker_static_fid = nullptr;
static jfieldID g_hooker_ret_fid = nullptr;  // optional: char returnType on Hooker
static jmethodID g_method_invoke = nullptr;  // java.lang.reflect.Method.invoke

// Cached boot-class method IDs for resolution (stable for process lifetime).
static jmethodID g_cgetDeclaredMethods = nullptr;
static jmethodID g_cgetName = nullptr;
static jmethodID g_cgetSuperclass = nullptr;
static jmethodID g_cgetInterfaces = nullptr;
static jmethodID g_mgetName = nullptr;
static jmethodID g_mgetParameterTypes = nullptr;
static jmethodID g_mgetReturnType = nullptr;
static jmethodID g_mgetModifiers = nullptr;

// =====================================================================
// Env helpers
// =====================================================================

static JNIEnv *get_env() {
    if (!g_vm) return nullptr;
    JNIEnv *env = nullptr;
    g_vm->GetEnv((void **)&env, JNI_VERSION_1_6);
    if (!env) g_vm->AttachCurrentThread(&env, nullptr);
    return env;
}

static bool release_if_tracked(jobject global) {
    if (!global) return false;
    JNIEnv *env = get_env();
    if (!env) return false;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto it = g_global_refs.begin(); it != g_global_refs.end(); ++it) {
            if (*it == global) {
                g_global_refs.erase(it);
                found = true;
                break;
            }
        }
    }
    if (found) env->DeleteGlobalRef(global);
    return found;
}

// =====================================================================
// Signature parser
// =====================================================================

// Counts the declared arguments of a JNI signature and records the return
// type char. Deliberately thin: it delegates to fkiab::parse_sig_arg_types
// (json_util.h), which is the one signature walker in this tree that is
// bounds-checked. The previous hand-rolled walker advanced past the
// terminator on a truncated signature (`p++; ret_type = *p;` read one byte
// past the buffer) and had no way to report an unterminated `L...;`.
struct SigParser {
    int num_args = 0;
    char ret_type = 'V';
    // Per-position JNI type chars, filled by parse(). The varargs callers below
    // walk this instead of re-reading the signature string, so there is exactly
    // one place that decides where one argument ends and the next begins.
    std::vector<char> types;

    bool parse(const char *sig) {
        num_args = 0;
        ret_type = 'V';
        types.clear();
        char rt = 0;
        if (!fkiab::parse_sig_arg_types(sig, types, &rt)) return false;
        num_args = static_cast<int>(types.size());
        ret_type = rt;
        return true;
    }
};

// =====================================================================
// Class finding
// =====================================================================

// The class cache has its own lock and is NEVER held across a call into the
// VM. Class.forName is a full class load: it takes ART locks, and the caller
// is usually a hook callback that already holds gum's JS mutex. Holding
// g_mutex across it inverted lock order against the weak-ref finaliser path
// (JS mutex -> jb_release -> g_mutex) and could deadlock the app inside a
// hooked method.
static std::mutex g_class_mutex;

// One in-flight resolution per class name, so two threads that miss the cache
// at the same time don't both call forName and don't mint two global refs.
struct ClassInFlight {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    jclass result = nullptr;
    std::thread::id owner;
};
static std::unordered_map<std::string, std::shared_ptr<ClassInFlight>> g_class_inflight;

// Resolve dotName through the loader chain. Called with no lock held.
// Returns a NEW global ref, or nullptr.
static jclass resolve_class_uncached(JNIEnv *env, const char *dotName) {
    // Snapshot the loaders under the lock, then release it before touching the
    // VM. Both fields are written once during startup.
    jobject primary = nullptr;
    jobject fallback = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        primary = g_bridgeClassLoader ? g_bridgeClassLoader : g_appClassLoader;
        fallback = g_appClassLoader;
    }
    if (!primary) return nullptr;

    // java.lang.Class and forName are stable for the process, so they are
    // resolved once instead of on every cache miss.
    if (!g_class_forName) {
        jclass c = env->FindClass("java/lang/Class");
        if (!c) {
            env->ExceptionClear();
            return nullptr;
        }
        g_class_forName = env->GetStaticMethodID(c, "forName",
            "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
        if (!g_class_forName) {
            env->ExceptionClear();
            env->DeleteLocalRef(c);
            return nullptr;
        }
        // Hold a global so the cached jmethodID stays valid for the process.
        g_java_lang_Class = (jclass)env->NewGlobalRef(c);
        env->DeleteLocalRef(c);
        if (!g_java_lang_Class) {
            g_class_forName = nullptr;
            return nullptr;
        }
    }
    jstring jname = env->NewStringUTF(dotName);
    jclass result = (jclass)env->CallStaticObjectMethod(g_java_lang_Class, g_class_forName,
        jname, JNI_FALSE, primary);
    if (env->ExceptionCheck() || !result) {
        env->ExceptionClear();
        result = nullptr;
        // The helper chain created at specialize time is rooted at boot (the
        // app loader does not exist yet) -- it cannot see app classes. Retry
        // directly with the app loader once discovery/JB_init has set it.
        if (fallback && primary != fallback) {
            vlog("JB_findClass: retry %s via app loader\n", dotName);
            result = (jclass)env->CallStaticObjectMethod(g_java_lang_Class, g_class_forName,
                jname, JNI_FALSE, fallback);
            if (env->ExceptionCheck() || !result) {
                env->ExceptionClear();
                result = nullptr;
            }
        }
    }
    env->DeleteLocalRef(jname);
    if (!result) return nullptr;

    jclass global = (jclass)env->NewGlobalRef(result);
    env->DeleteLocalRef(result);
    return global;
}

jclass JB_findClass(const char *dotName) {
    if (!dotName) return nullptr;

    JNIEnv *env = get_env();
    if (!env) return nullptr;

    std::shared_ptr<ClassInFlight> wait_for;
    {
        std::lock_guard<std::mutex> lock(g_class_mutex);
        auto it = g_class_cache.find(dotName);
        if (it != g_class_cache.end()) return it->second;

        auto inflight = g_class_inflight.find(dotName);
        if (inflight != g_class_inflight.end()) {
            // Someone else is already resolving this name. Wait for them
            // unless we are that someone (re-entrant resolution would deadlock
            // waiting on ourselves), in which case just resolve directly.
            if (inflight->second->owner != std::this_thread::get_id()) {
                wait_for = inflight->second;
            }
        } else {
            auto entry = std::make_shared<ClassInFlight>();
            entry->owner = std::this_thread::get_id();
            g_class_inflight.emplace(dotName, entry);
        }
    }

    if (wait_for) {
        std::unique_lock<std::mutex> lock(wait_for->mutex);
        wait_for->cv.wait(lock, [&] { return wait_for->done; });
        return wait_for->result;
    }

    // We are the resolver for this name. No lock is held here.
    jclass global = resolve_class_uncached(env, dotName);

    {
        std::lock_guard<std::mutex> lock(g_class_mutex);
        if (global) {
            auto inserted = g_class_cache.emplace(dotName, global);
            if (!inserted.second) {
                // Lost a race to an identical resolution; keep the first.
                global = inserted.first->second;
            }
        }
        auto inflight = g_class_inflight.find(dotName);
        if (inflight != g_class_inflight.end()) {
            std::lock_guard<std::mutex> done_lock(inflight->second->mutex);
            inflight->second->result = global;
            inflight->second->done = true;
            inflight->second->cv.notify_all();
            // Erase only after waking waiters; they hold their own shared_ptr.
            g_class_inflight.erase(inflight);
        }
    }

    if (!global) {
        flog("JB_findClass: %s not found\n", dotName);
        return nullptr;
    }
    flog("JB_findClass: %s -> %p\n", dotName, global);
    return global;
}

// =====================================================================
// Method resolution (no class initialization, walks supers/interfaces)
// =====================================================================

static std::string desc_of_class(JNIEnv *env, jclass c) {
    jstring jn = (jstring)env->CallObjectMethod(c, g_cgetName);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return ""; }
    if (!jn) return "";
    const char *n = env->GetStringUTFChars(jn, nullptr);
    if (!n) { env->DeleteLocalRef(jn); return ""; }
    std::string out;
    if (strcmp(n, "int") == 0) out = "I";
    else if (strcmp(n, "boolean") == 0) out = "Z";
    else if (strcmp(n, "long") == 0) out = "J";
    else if (strcmp(n, "float") == 0) out = "F";
    else if (strcmp(n, "double") == 0) out = "D";
    else if (strcmp(n, "short") == 0) out = "S";
    else if (strcmp(n, "byte") == 0) out = "B";
    else if (strcmp(n, "char") == 0) out = "C";
    else if (strcmp(n, "void") == 0) out = "V";
    else if (n[0] == '[') {
        out = n;
        for (auto &ch : out) if (ch == '.') ch = '/';
    } else {
        out = "L";
        for (const char *q = n; *q; q++) out += (*q == '.') ? '/' : *q;
        out += ";";
    }
    env->ReleaseStringUTFChars(jn, n);
    env->DeleteLocalRef(jn);
    return out;
}

// Returns a local ref to the java.lang.reflect.Method, or nullptr.
static jobject resolve_declared(JNIEnv *env, jclass cls, const char *name,
                                const char *sig, bool *out_static) {
    *out_static = false;
    vlog("resolve_declared: enter name=%s sig=%s\n", name, sig);

    std::vector<jclass> queue;
    queue.push_back(cls);
    jobject result = nullptr;

    for (size_t qi = 0; qi < queue.size() && !result; qi++) {
        jclass cur = queue[qi];
        vlog("resolve_declared: qi=%zu cur=%p\n", qi, (void *)cur);

        jobjectArray methods = (jobjectArray)env->CallObjectMethod(cur, g_cgetDeclaredMethods);
        vlog("resolve_declared: getDeclaredMethods -> %p\n", (void *)methods);
        if (env->ExceptionCheck()) { env->ExceptionClear(); continue; }
        if (!methods) continue;

        jsize n = env->GetArrayLength(methods);
        vlog("resolve_declared: n=%d\n", (int)n);
        for (jsize i = 0; i < n && !result; i++) {
            jobject m = env->GetObjectArrayElement(methods, i);
            if (!m) continue;

            jstring jmn = (jstring)env->CallObjectMethod(m, g_mgetName);
            const char *mn = jmn ? env->GetStringUTFChars(jmn, nullptr) : nullptr;
            bool name_ok = mn && strcmp(mn, name) == 0;
            if (jmn) {
                if (mn) env->ReleaseStringUTFChars(jmn, mn);
                env->DeleteLocalRef(jmn);
            }
            if (!name_ok) { env->DeleteLocalRef(m); continue; }
            vlog("resolve_declared: name match at i=%d m=%p\n", (int)i, (void *)m);

            jobjectArray params = (jobjectArray)env->CallObjectMethod(m, g_mgetParameterTypes);
            jclass retCls = (jclass)env->CallObjectMethod(m, g_mgetReturnType);
            if (env->ExceptionCheck()) { env->ExceptionClear(); env->DeleteLocalRef(m); continue; }

            std::string desc = "(";
            if (params) {
                jsize pn = env->GetArrayLength(params);
                for (jsize pi = 0; pi < pn; pi++) {
                    jclass pc = (jclass)env->GetObjectArrayElement(params, pi);
                    desc += desc_of_class(env, pc);
                    env->DeleteLocalRef(pc);
                }
            }
            env->DeleteLocalRef(params);
            desc += ")";
            if (retCls) desc += desc_of_class(env, retCls);
            if (retCls) env->DeleteLocalRef(retCls);

            if (desc == sig) {
                vlog("resolve_declared: sig match desc=%s\n", desc.c_str());
                jint mods = env->CallIntMethod(m, g_mgetModifiers);
                if (env->ExceptionCheck()) { env->ExceptionClear(); env->DeleteLocalRef(m); continue; }
                *out_static = (mods & 0x0008) != 0;
                result = m;  // keep as result local ref
                vlog("resolve_declared: result=%p static=%d\n", (void *)result, (int)*out_static);
            } else {
                env->DeleteLocalRef(m);
            }
        }
        env->DeleteLocalRef(methods);
        vlog("resolve_declared: methods deleted, queue size=%zu\n", queue.size());

        // Queue superclass + interfaces (visited check by identity).
        jclass super = (jclass)env->CallObjectMethod(cur, g_cgetSuperclass);
        if (super) {
            bool seen = false;
            for (jclass v : queue) if (env->IsSameObject(v, super)) { seen = true; break; }
            if (!seen) queue.push_back(super);
            else env->DeleteLocalRef(super);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();

        jobjectArray ifaces = (jobjectArray)env->CallObjectMethod(cur, g_cgetInterfaces);
        if (ifaces) {
            jsize ni = env->GetArrayLength(ifaces);
            for (jsize i = 0; i < ni; i++) {
                jclass ic = (jclass)env->GetObjectArrayElement(ifaces, i);
                bool seen = false;
                for (jclass v : queue) if (env->IsSameObject(v, ic)) { seen = true; break; }
                if (!seen) queue.push_back(ic);
                else env->DeleteLocalRef(ic);
            }
            env->DeleteLocalRef(ifaces);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    // queue[0] is the input cls (a global ref from JB_findClass) — never
    // DeleteLocalRef it. Entries pushed later (super/ifaces) are local refs.
    for (size_t qi = 1; qi < queue.size(); qi++) env->DeleteLocalRef(queue[qi]);
    return result;
}

// =====================================================================
// Hook callback from Hooker.onCall (runs on a proper Java thread)
// =====================================================================

static jobject Hooker_onCall(JNIEnv *env, jclass, jint hookId, jobjectArray args) {
    std::shared_ptr<HookEntry> entry = acquire_hook_entry(hookId);
    if (!entry) {
        // Slot not published (or already torn down): run the original.
        return (jobject)g_orig_sentinel;
    }

    // A hook can fire the instant lsplant swaps the entry point, before
    // hook_install has stored the backup. Waiting here (instead of returning
    // ORIG immediately) means Hooker.callback always sees a non-null backup.
    // Never wait on ourselves: a self-call from inside installation would
    // deadlock, and running the original is the correct answer there anyway.
    //
    // Bounded: if the installer dies or an exit path forgets to release the
    // latch, an indefinite wait would hang the app inside its own method.
    // Falling through to ORIG after 5s costs one unhooked call, not the app.
    if (!entry->ready.load(std::memory_order_acquire) &&
        entry->installer != std::this_thread::get_id()) {
        std::unique_lock<std::mutex> lock(entry->ready_mutex);
        if (!entry->ready_cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return entry->ready.load(std::memory_order_acquire);
            })) {
            static std::atomic<bool> warned{false};
            if (!warned.exchange(true)) {
                flog("Hooker_onCall[%d]: install latch never released; running "
                     "the original\n", hookId);
                LOGW("Hooker_onCall: install latch stuck for a hook id");
            }
        }
    }

    entry->call_count.fetch_add(1, std::memory_order_relaxed);

    jobject this_obj = nullptr;
    if (!entry->is_static && args) this_obj = env->GetObjectArrayElement(args, 0);

    jobject repl = nullptr;
    bool skip = false;

    if (entry->js_fn) {
        typedef int (*JsFn)(void *, void *, void *);
        jobject slot_val = nullptr;
        int r = ((JsFn)entry->js_fn)((void *)this_obj, (void *)args, (void *)&slot_val);
        if (r != 0) {
            skip = true;
            repl = slot_val;
        }
    } else if (entry->cb) {
        jobject r = nullptr;
        skip = entry->cb(hookId, this_obj, args, &r) != 0;
        repl = r;
    } else if (entry->cb_obj && entry->cb_mid) {
        // Java-side billing handler. Contract mirrors Hooker.callback:
        // returning Hooker.ORIG runs the original, anything else replaces it.
        jobject r = env->CallObjectMethod(entry->cb_obj, entry->cb_mid, args);
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            r = nullptr;
        }
        if (r && g_orig_sentinel && env->IsSameObject(r, g_orig_sentinel)) {
            env->DeleteLocalRef(r);
            skip = false;
        } else {
            skip = true;
            repl = r;
        }
    }

    jobject result;
    if (!skip) {
        result = (jobject)g_orig_sentinel;
    } else {
        result = repl ? (jobject)env->NewLocalRef(repl) : nullptr;
        if (repl) release_if_tracked(repl);
    }

    // No manual DeleteLocalRef(this_obj) here.
    //
    // onCall is a `static native` (helper Hooker.java), so it is entered
    // through a JNI trampoline with its own local-reference frame: this_obj
    // (from GetObjectArrayElement) and every other local ref made in this body
    // is released when the native method returns. The explicit delete was
    // therefore redundant -- and unsafe, because this_obj is the very object the
    // Java-side callback runs against (Hooker.callback -> onCall -> callback may
    // release it), so the delete could hit a slot ART had already freed.
    //
    // Observed crash on BillingClient.Builder.setListener:
    //   Hooker_onCall -> DeleteLocalRef -> CheckJNI error path
    //   -> Thread::DumpJavaStack -> ArtMethod::GetOatMethodQuickCode
    //   -> SIGSEGV SEGV_MAPERR, fault addr 0x10
    // That is an error report, not a stack overflow; it only surfaced once the
    // QuickJS stack fix let hook bodies actually run.
    //
    // The DeleteLocalRef(r) above is left in place on purpose: r comes from
    // CallObjectMethod in this same frame and is only deleted after an
    // IsSameObject check against the global sentinel, so it cannot alias a slot
    // released by the callback.
    (void)this_obj;
    return result;
}

// =====================================================================
// Hook installation
// =====================================================================

// qzx.hlp.Hooker.hook(Method, Object, String) -- Java-side entry point.
static jint Hooker_hook(JNIEnv *env, jclass, jobject target, jobject handler,
                        jstring cbName) {
    if (!target || !handler || !cbName) return -1;
    const char *name = env->GetStringUTFChars(cbName, nullptr);
    if (!name) return -1;
    int id = JB_hookReflectMethod(target, handler, name);
    env->ReleaseStringUTFChars(cbName, name);
    return id;
}

// qzx.hlp.Hooker.log(String) -- route Java-side logs into the module log.
static void Hooker_log(JNIEnv *, jclass, jstring msg) {
    if (!msg) return;
    JNIEnv *e = get_env();
    if (!e) return;
    const char *m = e->GetStringUTFChars(msg, nullptr);
    if (!m) return;
    flog("%s\n", m);
    e->ReleaseStringUTFChars(msg, m);
}

static char ret_type_of(const char *sig) {
    const char *r = strrchr(sig, ')');
    return r ? r[1] : 'V';
}

// Build "(<params>)<ret>" for a reflected java.lang.reflect.Method and report
// whether it is static. Used by JB_hookReflectMethod, where we are handed a
// Method object instead of a name+descriptor pair.
static bool sig_of_method(JNIEnv *env, jobject method, std::string *out,
                          bool *is_static) {
    jclass mcls = env->GetObjectClass(method);
    if (!mcls) return false;
    jmethodID getParamTypes =
        env->GetMethodID(mcls, "getParameterTypes", "()[Ljava/lang/Class;");
    jmethodID getReturnType =
        env->GetMethodID(mcls, "getReturnType", "()Ljava/lang/Class;");
    jmethodID getModifiers = env->GetMethodID(mcls, "getModifiers", "()I");
    if (!getParamTypes || !getReturnType || !getModifiers) {
        env->ExceptionClear();
        env->DeleteLocalRef(mcls);
        return false;
    }

    jobjectArray params =
        (jobjectArray)env->CallObjectMethod(method, getParamTypes);
    jobject ret = env->CallObjectMethod(method, getReturnType);
    jint mods = env->CallIntMethod(method, getModifiers);
    if (env->ExceptionCheck() || !params || !ret) {
        env->ExceptionClear();
        env->DeleteLocalRef(mcls);
        if (params) env->DeleteLocalRef(params);
        if (ret) env->DeleteLocalRef(ret);
        return false;
    }

    std::string sig = "(";
    bool ok = true;
    jsize n = env->GetArrayLength(params);
    for (jsize i = 0; i < n; i++) {
        jclass p = (jclass)env->GetObjectArrayElement(params, i);
        if (!p) {
            ok = false;
            break;
        }
        std::string d = desc_of_class(env, p);
        env->DeleteLocalRef(p);
        if (d.empty()) {
            ok = false;
            break;
        }
        sig += d;
    }
    if (ok) {
        std::string r = desc_of_class(env, (jclass)ret);
        if (r.empty())
            ok = false;
        else
            sig += ")" + r;
    }
    env->DeleteLocalRef(params);
    env->DeleteLocalRef(ret);
    env->DeleteLocalRef(mcls);
    if (!ok) return false;

    if (is_static) *is_static = (mods & 0x08) != 0;  // java.lang.reflect.Modifier.STATIC
    *out = sig;
    return true;
}

// Core install path: allocate a slot, build the Hooker trampoline object and
// hand everything to lsplant. `target` is a local java.lang.reflect.Method
// owned by the caller (which frees it afterwards); we take our own global ref.
static int hook_install(JNIEnv *env, jobject target, bool is_static,
                        const std::string &sig, JB_HookFn cb, void *js_fn,
                        jobject handler, const char *cb_name) {
    if (!target) return kHookErrTarget;
    if (!g_helper_ready) {
        flog("JB_hook: helper not ready\n");
        return kHookErrNotReady;
    }
    if (!gj_lsplant_ready()) {
        flog("JB_hook: hook runtime not ready\n");
        return kHookErrNotReady;
    }

    int id = -1;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (int i = 0; i < kMaxHooks; i++) {
            if (!g_slots[i].entry && !g_slots[i].reserved) {
                g_slots[i].reserved = true;
                id = i;
                break;
            }
        }
    }
    if (id < 0) {
        flog("JB_hook: no slots\n");
        return kHookErrNoSlots;
    }

    // Resolve the Java-side callback (method name on the handler object with
    // the Hooker.callback shape) before anything goes live.
    jobject handlerG = nullptr;
    jmethodID cb_mid = nullptr;
    if (handler) {
        jclass hc = env->GetObjectClass(handler);
        cb_mid = hc ? env->GetMethodID(hc, cb_name,
                                       "([Ljava/lang/Object;)Ljava/lang/Object;")
                    : nullptr;
        if (hc) env->DeleteLocalRef(hc);
        if (!cb_mid) {
            env->ExceptionClear();
            flog("JB_hook: java callback %s not found\n", cb_name);
            std::lock_guard<std::mutex> lock(g_mutex);
            g_slots[id].reserved = false;
            return kHookErrCallback;
        }
        handlerG = env->NewGlobalRef(handler);
        if (!handlerG) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_slots[id].reserved = false;
            return kHookErrCallback;
        }
    }

    auto entry = std::make_shared<HookEntry>();
    entry->sig = sig;
    entry->is_static = is_static;
    entry->ret_type = ret_type_of(sig.c_str());
    entry->cb = cb;
    entry->js_fn = js_fn;
    entry->cb_obj = handlerG;
    entry->cb_mid = cb_mid;

    jobject hooker = env->NewObject(g_hooker_cls, g_hooker_ctor);
    if (!hooker || env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("JB_hook: hooker alloc fail\n");
        std::lock_guard<std::mutex> lock(g_mutex);
        g_slots[id].reserved = false;
        return kHookErrAlloc;
    }
    env->SetIntField(hooker, g_hooker_id_fid, id);
    env->SetBooleanField(hooker, g_hooker_static_fid, is_static ? JNI_TRUE : JNI_FALSE);
    if (g_hooker_ret_fid) {
        env->SetCharField(hooker, g_hooker_ret_fid, (jchar)entry->ret_type);
    }

    // Published BEFORE lsplant::Hook so the trampoline never sees a slot
    // without an entry. entry->ready stays false until the backup is stored,
    // so an early call blocks in onCall and then runs the original.
    entry->installer = std::this_thread::get_id();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_slots[id].entry = entry;
        // reserved stays true: the slot is published but not yet installable.
    }

    vlog("JB_hook: calling lsplant::Hook target=%p hooker=%p cb=%p\n",
         (void *)target, (void *)hooker, (void *)g_callback_method);
    flog("JB_hook: before lsplant::Hook %s static=%d\n", sig.c_str(),
         (int)is_static);
    jobject backup = lsplant::Hook(env, target, hooker, g_callback_method);
    flog("JB_hook: lsplant::Hook returned %p for %s\n", (void *)backup,
         sig.c_str());
    if (!backup) {
        flog("JB_hook: runtime hook fail %s\n", sig.c_str());
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_slots[id].entry == entry) g_slots[id].entry.reset();
            g_slots[id].reserved = false;
        }
        // Wake anything that raced in on this slot so it stops waiting.
        mark_install_done(entry, nullptr, nullptr);
        env->DeleteLocalRef(hooker);
        return kHookErrRuntime;
    }
    env->SetObjectField(hooker, g_hooker_backup_fid, backup);

    // lsplant::Hook returns a GLOBAL ref, so entry owns it directly (verified
    // in external/lsplant .../lsplant.cc: JNI_NewGlobalRef before return).
    // mark_install_done stores both and releases the latch.
    entry->target = (jobject)env->NewGlobalRef(target);
    mark_install_done(entry, (jobject)backup, entry->target);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_slots[id].reserved = false;
    }

    env->DeleteLocalRef(hooker);
    // backup is a global ref owned by entry->backup — do not DeleteLocalRef.

    flog("JB_hook[%d]: %s static=%d java=%d\n", id, sig.c_str(), (int)is_static,
         handler ? 1 : 0);
    return id;
}

static int hook_common(JNIEnv *env, jclass cls, const char *name, const char *sig,
                       JB_HookFn cb, void *js_fn, jobject cb_obj,
                       const char *cb_name) {
    vlog("JB_hook_common: enter name=%s sig=%s cls=%p cb=%p js=%p\n",
         name ? name : "(null)", sig ? sig : "(null)", (void *)cls, (void *)cb, js_fn);
    if (!cls || !sig || (!cb && !js_fn && !cb_obj)) return -1;

    bool is_static = false;
    jobject target = resolve_declared(env, cls, name, sig, &is_static);
    vlog("JB_hook_common: resolve target=%p static=%d\n", (void *)target, (int)is_static);
    if (!target) {
        flog("JB_hook: resolve fail %s%s\n", name, sig);
        return -1;
    }
    int id = hook_install(env, target, is_static, sig, cb, js_fn, cb_obj, cb_name);
    env->DeleteLocalRef(target);
    return id;
}

int JB_hookMethod(jclass cls, const char *name, const char *sig, JB_HookFn cb) {
    JNIEnv *env = get_env();
    if (!env) return -1;
    return hook_common(env, cls, name, sig, cb, nullptr, nullptr, nullptr);
}

int JB_hookConstructor(jclass cls, const char *sig, JB_HookFn cb) {
    JNIEnv *env = get_env();
    if (!env) return -1;
    return hook_common(env, cls, "<init>", sig, cb, nullptr, nullptr, nullptr);
}

int JB_hookMethodJs(jclass cls, const char *name, const char *sig, void *jsFn) {
    JNIEnv *env = get_env();
    if (!env) return kHookErrNotReady;
    return hook_common(env, cls, name, sig, nullptr, jsFn, nullptr, nullptr);
}

int JB_hookConstructorJs(jclass cls, const char *sig, void *jsFn) {
    JNIEnv *env = get_env();
    if (!env) return kHookErrNotReady;
    return hook_common(env, cls, "<init>", sig, nullptr, jsFn, nullptr, nullptr);
}

// Hook a method handed to us as an already-resolved java.lang.reflect.Method.
// This is the shape DexKit gives us (MethodData.getMethodInstance), so the
// Java side never has to round-trip a method back to name+descriptor.
int JB_hookReflectMethod(jobject target, jobject handler, const char *cb_name) {
    JNIEnv *env = get_env();
    if (!env || !target || !handler || !cb_name) return -1;

    std::string sig;
    bool is_static = false;
    if (!sig_of_method(env, target, &sig, &is_static)) {
        flog("JB_hook: cannot describe target method\n");
        return -1;
    }
    return hook_install(env, target, is_static, sig, nullptr, nullptr, handler,
                        cb_name);
}

bool JB_unhook(int hookId) {
    if (hookId < 0 || hookId >= kMaxHooks) return false;
    JNIEnv *env = get_env();
    if (!env) return false;

    std::shared_ptr<HookEntry> entry = acquire_hook_entry(hookId);
    if (!entry || !entry->target) return false;

    if (!lsplant::UnHook(env, entry->target)) {
        flog("JB_unhook[%d]: runtime unhook fail\n", hookId);
        return false;
    }

    // Detach the slot entry under g_mutex; the shared_ptr destructor releases
    // JNI global refs only after all in-flight callbacks / JB_callOriginal()
    // calls on other threads (or self-unhook on this thread) finish.
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_slots[hookId].entry == entry) {
            g_slots[hookId].entry.reset();
        }
    }
    flog("JB_unhook[%d]: ok\n", hookId);
    return true;
}

char JB_retTypeOf(int hookId) {
    std::shared_ptr<HookEntry> entry = acquire_hook_entry(hookId);
    return entry ? entry->ret_type : 0;
}

// =====================================================================
// callOriginal
// =====================================================================

static bool unbox_result(JNIEnv *env, jobject boxed, char t, jvalue *out) {
    if (t == 'V') {
        if (boxed) env->DeleteLocalRef(boxed);
        out->l = nullptr;
        return true;
    }
    if (t == 'L' || t == '[') {
        out->l = boxed;
        return true;
    }
    if (!boxed) {
        flog("callOriginal: null boxed result for primitive\n");
        return false;
    }
    jclass c = env->GetObjectClass(boxed);
    const char *mname = nullptr;
    const char *msig = nullptr;
    switch (t) {
        case 'Z': mname = "booleanValue"; msig = "()Z"; break;
        case 'B': mname = "byteValue"; msig = "()B"; break;
        case 'C': mname = "charValue"; msig = "()C"; break;
        case 'S': mname = "shortValue"; msig = "()S"; break;
        case 'I': mname = "intValue"; msig = "()I"; break;
        case 'J': mname = "longValue"; msig = "()J"; break;
        case 'F': mname = "floatValue"; msig = "()F"; break;
        case 'D': mname = "doubleValue"; msig = "()D"; break;
        default:
            env->DeleteLocalRef(c);
            env->DeleteLocalRef(boxed);
            return false;
    }
    jmethodID m = env->GetMethodID(c, mname, msig);
    env->DeleteLocalRef(c);
    if (!m) {
        env->ExceptionClear();
        env->DeleteLocalRef(boxed);
        return false;
    }
    switch (t) {
        case 'Z': out->z = env->CallBooleanMethod(boxed, m); break;
        case 'B': out->b = env->CallByteMethod(boxed, m); break;
        case 'C': out->c = env->CallCharMethod(boxed, m); break;
        case 'S': out->s = env->CallShortMethod(boxed, m); break;
        case 'I': out->i = env->CallIntMethod(boxed, m); break;
        case 'J': out->j = env->CallLongMethod(boxed, m); break;
        case 'F': out->f = env->CallFloatMethod(boxed, m); break;
        case 'D': out->d = env->CallDoubleMethod(boxed, m); break;
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        env->DeleteLocalRef(boxed);
        return false;
    }
    env->DeleteLocalRef(boxed);
    return true;
}

jvalue JB_callOriginal(int hookId, jobjectArray args) {
    jvalue r = {};
    if (!args) return r;
    JNIEnv *env = get_env();
    if (!env) return r;
    std::shared_ptr<HookEntry> entry = acquire_hook_entry(hookId);
    if (!entry || !entry->backup) return r;

    jobject recv = nullptr;
    jobject argArr = args;
    jobjectArray localCopy = nullptr;
    if (!entry->is_static) {
        recv = env->GetObjectArrayElement(args, 0);
        jsize n = env->GetArrayLength(args);
        jclass objCls = env->FindClass("java/lang/Object");
        localCopy = env->NewObjectArray(n > 0 ? n - 1 : 0, objCls, nullptr);
        env->DeleteLocalRef(objCls);
        for (jsize i = 1; i < n; i++) {
            jobject a = env->GetObjectArrayElement(args, i);
            env->SetObjectArrayElement(localCopy, i - 1, a);
            if (a) env->DeleteLocalRef(a);
        }
        argArr = localCopy;
    }

    jvalue invokeArgs[2];
    invokeArgs[0].l = recv;
    invokeArgs[1].l = argArr;

    jobject res = env->CallObjectMethodA(entry->backup, g_method_invoke, invokeArgs);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("JB_callOriginal[%d]: exception\n", hookId);
    }

    if (recv) env->DeleteLocalRef(recv);
    if (localCopy) env->DeleteLocalRef(localCopy);

    if (!unbox_result(env, res, entry->ret_type, &r)) {
        flog("JB_callOriginal[%d]: unbox fail\n", hookId);
    }
    return r;
}

// =====================================================================
// Method calling via JNI
// =====================================================================

enum CallKind { CALL_STATIC, CALL_VIRTUAL, CALL_NONVIRTUAL };

static jvalue call_parsed(JNIEnv *env, CallKind kind, jobject objOrCls,
                          jclass nonvirtCls, const char *name, const char *sig,
                          va_list va) {
    jvalue result = {};
    SigParser sp;
    if (!sp.parse(sig)) {
        flog("JB_call: bad sig %s\n", sig);
        return result;
    }

    jvalue *jargs = nullptr;
    if (sp.num_args > 0) {
        jargs = new jvalue[sp.num_args];
        for (int i = 0; i < sp.num_args; i++) {
            char t = sp.types[(size_t)i];
            switch (t) {
                case 'L': case '[':
                    jargs[i].l = va_arg(va, jobject);
                    break;
                case 'Z': jargs[i].z = (jboolean)va_arg(va, int); break;
                case 'B': jargs[i].b = (jbyte)va_arg(va, int); break;
                case 'C': jargs[i].c = (jchar)va_arg(va, int); break;
                case 'S': jargs[i].s = (jshort)va_arg(va, int); break;
                case 'I': jargs[i].i = va_arg(va, jint); break;
                case 'J': jargs[i].j = va_arg(va, jlong); break;
                case 'F': jargs[i].f = va_arg(va, double); break;
                case 'D': jargs[i].d = va_arg(va, double); break;
                default: break;
            }
        }
    }

    jmethodID mid;
    jclass targetCls;
    if (kind == CALL_NONVIRTUAL) {
        targetCls = nonvirtCls;
    } else if (kind == CALL_STATIC) {
        targetCls = (jclass)objOrCls;
    } else {
        targetCls = env->GetObjectClass((jobject)objOrCls);
    }

    if (kind == CALL_STATIC) {
        mid = env->GetStaticMethodID(targetCls, name, sig);
    } else {
        mid = env->GetMethodID(targetCls, name, sig);
    }
    if (!mid) {
        env->ExceptionClear();
        flog("JB_call: method %s%s not found\n", name, sig);
        delete[] jargs;
        // targetCls is a fresh local ref for virtual calls; the success path
        // deletes it below, so this early return has to as well.
        if (kind == CALL_VIRTUAL) env->DeleteLocalRef(targetCls);
        return result;
    }

    char rt = sp.ret_type;
    switch (rt) {
        case 'V':
            if (kind == CALL_STATIC) env->CallStaticVoidMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) env->CallNonvirtualVoidMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else env->CallVoidMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'Z':
            if (kind == CALL_STATIC) result.z = env->CallStaticBooleanMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.z = env->CallNonvirtualBooleanMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.z = env->CallBooleanMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'B':
            if (kind == CALL_STATIC) result.b = env->CallStaticByteMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.b = env->CallNonvirtualByteMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.b = env->CallByteMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'C':
            if (kind == CALL_STATIC) result.c = env->CallStaticCharMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.c = env->CallNonvirtualCharMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.c = env->CallCharMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'S':
            if (kind == CALL_STATIC) result.s = env->CallStaticShortMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.s = env->CallNonvirtualShortMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.s = env->CallShortMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'I':
            if (kind == CALL_STATIC) result.i = env->CallStaticIntMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.i = env->CallNonvirtualIntMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.i = env->CallIntMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'J':
            if (kind == CALL_STATIC) result.j = env->CallStaticLongMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.j = env->CallNonvirtualLongMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.j = env->CallLongMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'F':
            if (kind == CALL_STATIC) result.f = env->CallStaticFloatMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.f = env->CallNonvirtualFloatMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.f = env->CallFloatMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'D':
            if (kind == CALL_STATIC) result.d = env->CallStaticDoubleMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.d = env->CallNonvirtualDoubleMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.d = env->CallDoubleMethodA((jobject)objOrCls, mid, jargs);
            break;
        case 'L':
        case '[':
            if (kind == CALL_STATIC) result.l = env->CallStaticObjectMethodA(targetCls, mid, jargs);
            else if (kind == CALL_NONVIRTUAL) result.l = env->CallNonvirtualObjectMethodA((jobject)objOrCls, targetCls, mid, jargs);
            else result.l = env->CallObjectMethodA((jobject)objOrCls, mid, jargs);
            break;
        default:
            flog("JB_call: unknown return type %c\n", rt);
            break;
    }

    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("JB_call: exception in %s%s\n", name, sig);
    }
    if (kind == CALL_VIRTUAL) env->DeleteLocalRef(targetCls);
    delete[] jargs;
    return result;
}

jvalue JB_callStatic(jclass cls, const char *name, const char *sig, ...) {
    JNIEnv *env = get_env();
    jvalue r = {};
    if (!env || !cls) return r;
    va_list va;
    va_start(va, sig);
    r = call_parsed(env, CALL_STATIC, cls, nullptr, name, sig, va);
    va_end(va);
    return r;
}

jvalue JB_callVirtual(jobject obj, const char *name, const char *sig, ...) {
    JNIEnv *env = get_env();
    jvalue r = {};
    if (!env || !obj) return r;
    va_list va;
    va_start(va, sig);
    r = call_parsed(env, CALL_VIRTUAL, obj, nullptr, name, sig, va);
    va_end(va);
    return r;
}

jvalue JB_callNonVirtual(jobject obj, jclass cls, const char *name,
                         const char *sig, ...) {
    JNIEnv *env = get_env();
    jvalue r = {};
    if (!env || !obj || !cls) return r;
    va_list va;
    va_start(va, sig);
    r = call_parsed(env, CALL_NONVIRTUAL, obj, cls, name, sig, va);
    va_end(va);
    return r;
}

jobject JB_newObject(jclass cls, const char *sig, ...) {
    JNIEnv *env = get_env();
    if (!env || !cls) return nullptr;
    SigParser sp;
    if (!sp.parse(sig)) return nullptr;

    jvalue *jargs = nullptr;
    if (sp.num_args > 0) {
        jargs = new jvalue[sp.num_args];
        va_list va;
        va_start(va, sig);
        for (int i = 0; i < sp.num_args; i++) {
            char t = sp.types[(size_t)i];
            switch (t) {
                case 'L': case '[':
                    jargs[i].l = va_arg(va, jobject);
                    break;
                case 'Z': jargs[i].z = (jboolean)va_arg(va, int); break;
                case 'B': jargs[i].b = (jbyte)va_arg(va, int); break;
                case 'C': jargs[i].c = (jchar)va_arg(va, int); break;
                case 'S': jargs[i].s = (jshort)va_arg(va, int); break;
                case 'I': jargs[i].i = va_arg(va, jint); break;
                case 'J': jargs[i].j = va_arg(va, jlong); break;
                case 'F': jargs[i].f = va_arg(va, double); break;
                case 'D': jargs[i].d = va_arg(va, double); break;
                default: break;
            }
        }
        va_end(va);
    }

    jmethodID ctor = env->GetMethodID(cls, "<init>", sig);
    if (!ctor) {
        env->ExceptionClear();
        flog("JB_new: ctor %s not found\n", sig);
        delete[] jargs;
        return nullptr;
    }
    jobject obj = env->NewObjectA(cls, ctor, jargs);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("JB_new: exception\n");
    }
    delete[] jargs;
    return obj;
}

// =====================================================================
// Field access
// =====================================================================

static jvalue get_field_impl(JNIEnv *env, bool isStatic, jclass cls,
                             jobject obj, const char *name, const char *sig) {
    jvalue v = {};
    if (isStatic) {
        jfieldID fid = env->GetStaticFieldID(cls, name, sig);
        if (!fid) { env->ExceptionClear(); return v; }
        switch (sig[0]) {
            case 'Z': v.z = env->GetStaticBooleanField(cls, fid); break;
            case 'B': v.b = env->GetStaticByteField(cls, fid); break;
            case 'C': v.c = env->GetStaticCharField(cls, fid); break;
            case 'S': v.s = env->GetStaticShortField(cls, fid); break;
            case 'I': v.i = env->GetStaticIntField(cls, fid); break;
            case 'J': v.j = env->GetStaticLongField(cls, fid); break;
            case 'F': v.f = env->GetStaticFloatField(cls, fid); break;
            case 'D': v.d = env->GetStaticDoubleField(cls, fid); break;
            default:  v.l = env->GetStaticObjectField(cls, fid); break;
        }
    } else {
        jfieldID fid = env->GetFieldID(cls, name, sig);
        if (!fid) { env->ExceptionClear(); return v; }
        switch (sig[0]) {
            case 'Z': v.z = env->GetBooleanField(obj, fid); break;
            case 'B': v.b = env->GetByteField(obj, fid); break;
            case 'C': v.c = env->GetCharField(obj, fid); break;
            case 'S': v.s = env->GetShortField(obj, fid); break;
            case 'I': v.i = env->GetIntField(obj, fid); break;
            case 'J': v.j = env->GetLongField(obj, fid); break;
            case 'F': v.f = env->GetFloatField(obj, fid); break;
            case 'D': v.d = env->GetDoubleField(obj, fid); break;
            default:  v.l = env->GetObjectField(obj, fid); break;
        }
    }
    return v;
}

static void set_field_impl(JNIEnv *env, bool isStatic, jclass cls,
                           jobject obj, const char *name, const char *sig,
                           jvalue v) {
    if (isStatic) {
        jfieldID fid = env->GetStaticFieldID(cls, name, sig);
        if (!fid) { env->ExceptionClear(); return; }
        switch (sig[0]) {
            case 'Z': env->SetStaticBooleanField(cls, fid, v.z); break;
            case 'B': env->SetStaticByteField(cls, fid, v.b); break;
            case 'C': env->SetStaticCharField(cls, fid, v.c); break;
            case 'S': env->SetStaticShortField(cls, fid, v.s); break;
            case 'I': env->SetStaticIntField(cls, fid, v.i); break;
            case 'J': env->SetStaticLongField(cls, fid, v.j); break;
            case 'F': env->SetStaticFloatField(cls, fid, v.f); break;
            case 'D': env->SetStaticDoubleField(cls, fid, v.d); break;
            default:  env->SetStaticObjectField(cls, fid, v.l); break;
        }
    } else {
        jfieldID fid = env->GetFieldID(cls, name, sig);
        if (!fid) { env->ExceptionClear(); return; }
        switch (sig[0]) {
            case 'Z': env->SetBooleanField(obj, fid, v.z); break;
            case 'B': env->SetByteField(obj, fid, v.b); break;
            case 'C': env->SetCharField(obj, fid, v.c); break;
            case 'S': env->SetShortField(obj, fid, v.s); break;
            case 'I': env->SetIntField(obj, fid, v.i); break;
            case 'J': env->SetLongField(obj, fid, v.j); break;
            case 'F': env->SetFloatField(obj, fid, v.f); break;
            case 'D': env->SetDoubleField(obj, fid, v.d); break;
            default:  env->SetObjectField(obj, fid, v.l); break;
        }
    }
}

jvalue JB_getStaticField(jclass cls, const char *name, const char *sig) {
    JNIEnv *env = get_env();
    jvalue v = {};
    if (env && cls) v = get_field_impl(env, true, cls, nullptr, name, sig);
    return v;
}

void JB_setStaticField(jclass cls, const char *name, const char *sig, jvalue v) {
    JNIEnv *env = get_env();
    if (env && cls) set_field_impl(env, true, cls, nullptr, name, sig, v);
}

jvalue JB_getField(jobject obj, const char *name, const char *sig) {
    JNIEnv *env = get_env();
    jvalue v = {};
    if (env && obj) {
        jclass cls = env->GetObjectClass(obj);
        v = get_field_impl(env, false, cls, obj, name, sig);
        env->DeleteLocalRef(cls);
    }
    return v;
}

void JB_setField(jobject obj, const char *name, const char *sig, jvalue v) {
    JNIEnv *env = get_env();
    if (env && obj) {
        jclass cls = env->GetObjectClass(obj);
        set_field_impl(env, false, cls, obj, name, sig, v);
        env->DeleteLocalRef(cls);
    }
}

// =====================================================================
// Object helpers
// =====================================================================

jobject JB_newGlobal(jobject local) {
    JNIEnv *env = get_env();
    if (!env || !local) return nullptr;
    jobject g = env->NewGlobalRef(local);
    if (g) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_global_refs.push_back(g);
    }
    return g;
}

void JB_deleteGlobal(jobject global) {
    if (!global) return;
    JNIEnv *env = get_env();
    if (!env) return;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto it = g_global_refs.begin(); it != g_global_refs.end(); ++it) {
            if (*it == global) {
                g_global_refs.erase(it);
                break;
            }
        }
    }
    env->DeleteGlobalRef(global);
}

jstring JB_str(const char *utf8) {
    JNIEnv *env = get_env();
    if (!env || !utf8) return nullptr;
    return env->NewStringUTF(utf8);
}

char *JB_toCString(jstring s) {
    JNIEnv *env = get_env();
    if (!env || !s) return nullptr;
    const char *utf = env->GetStringUTFChars(s, nullptr);
    if (!utf) return nullptr;
    char *copy = strdup(utf);
    env->ReleaseStringUTFChars(s, utf);
    return copy;
}

// =====================================================================
// Helper DEX runtime setup
// =====================================================================

// DexKit 2.3.0's Kotlin API ships as a separate dex (DexKit AAR + kotlin-stdlib
// + flatbuffers). It is delivered next to the module config by install.sh and
// loaded into its own class loader so the helper dex -- whose classes call
// DexKit -- can see it through its parent chain. Locations come from the
// project config (project_paths().libs).
// The direct ByteBuffer we hand to InMemoryDexClassLoader must outlive the
// loader; keep the bytes alive for the process lifetime.
static std::vector<unsigned char> g_dexkit_dex_bytes;

// Dexkit.dex class loader (global ref), created at most once. Creating it
// early -- file read only, no libdexkit.so dlopen -- lets the helper loader
// parent through it before any DexKit natives exist, so the early
// Application.onCreate hook needs no DexKit while keeping one loader chain.
static jobject g_dexkit_cl = nullptr;  // global ref
static bool g_dexkit_natives_registered = false;

static jobject make_dexkit_loader(JNIEnv *env, jobject parent) {
    const std::string dex_path = project_paths().libs + "/dexkit.dex";
    FILE *f = fopen(dex_path.c_str(), "rb");
    if (!f) {
        flog("helper: cannot open %s\n", dex_path.c_str());
        return nullptr;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        flog("helper: %s is empty\n", dex_path.c_str());
        return nullptr;
    }
    g_dexkit_dex_bytes.resize((size_t)sz);
    size_t rd = fread(g_dexkit_dex_bytes.data(), 1, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz) {
        flog("helper: short read %s (%zu/%ld)\n", dex_path.c_str(), rd, sz);
        return nullptr;
    }

    jobject buf = env->NewDirectByteBuffer(g_dexkit_dex_bytes.data(), (jlong)sz);
    jclass imdcl = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    if (!buf || !imdcl) {
        env->ExceptionClear();
        flog("helper: dexkit loader preconditions failed\n");
        return nullptr;
    }
    jmethodID ctor = env->GetMethodID(imdcl, "<init>",
        "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    jobject cl = ctor ? env->NewObject(imdcl, ctor, buf, parent) : nullptr;
    env->DeleteLocalRef(buf);
    env->DeleteLocalRef(imdcl);
    if (!cl || env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("helper: dexkit loader create fail\n");
        return nullptr;
    }
    flog("helper: dexkit loader ok (%ld bytes) parent=%p\n", sz, parent);
    return cl;
}

// System classloader accessor (ClassLoader.getSystemClassLoader) -- the
// probe-verified fallback parent for loaders created before the app
// ClassLoader exists. Boot/framework classes resolve through its parent
// chain on every Android version, so a loader parented on it behaves like
// the later app-parented one for everything the helper/dexkit chain needs.
static jobject get_system_class_loader(JNIEnv *env) {
    jclass clCls = env->FindClass("java/lang/ClassLoader");
    if (!clCls) {
        env->ExceptionClear();
        return nullptr;
    }
    jmethodID gsys = env->GetStaticMethodID(clCls, "getSystemClassLoader",
                                            "()Ljava/lang/ClassLoader;");
    if (!gsys) env->ExceptionClear();
    jobject sys = gsys ? env->CallStaticObjectMethod(clCls, gsys) : nullptr;
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        sys = nullptr;
    }
    env->DeleteLocalRef(clCls);
    return sys;
}

// Diagnostic: describe the pending JNI exception (class, message, up to 2
// causes) at a loadClass failure site; consumes the exception.
static void flog_exc(JNIEnv *env, const char *where) {
    if (!env->ExceptionCheck()) {
        flog("helper: %s -> null (no exception)\n", where);
        return;
    }
    jthrowable th = env->ExceptionOccurred();
    env->ExceptionClear();
    std::string out = where;
    jobject cur = th;
    for (int i = 0; i < 3 && cur; i++) {
        jclass c = env->GetObjectClass(cur);
        jmethodID gn = c ? env->GetMethodID(c, "getName", "()Ljava/lang/String;") : nullptr;
        jmethodID gm = c ? env->GetMethodID(c, "getMessage", "()Ljava/lang/String;") : nullptr;
        jmethodID gc = c ? env->GetMethodID(c, "getCause", "()Ljava/lang/Throwable;") : nullptr;
        jstring jn = gn ? (jstring)env->CallObjectMethod(cur, gn) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); jn = nullptr; }
        jstring jm = gm ? (jstring)env->CallObjectMethod(cur, gm) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); jm = nullptr; }
        out += (i == 0) ? ": " : " <- ";
        if (jn) {
            const char *s = env->GetStringUTFChars(jn, nullptr);
            if (s) { out += s; env->ReleaseStringUTFChars(jn, s); }
            env->DeleteLocalRef(jn);
        }
        if (jm) {
            const char *s = env->GetStringUTFChars(jm, nullptr);
            if (s) { out += ": "; out += s; env->ReleaseStringUTFChars(jm, s); }
            env->DeleteLocalRef(jm);
        }
        jobject nj = gc ? env->CallObjectMethod(cur, gc) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); nj = nullptr; }
        if (c) env->DeleteLocalRef(c);
        cur = nj;
    }
    if (th) env->DeleteLocalRef(th);
    out += "\n";
    flog("%s", out.c_str());
}

// Probe: verify a fresh loader actually resolves its anchor class. Loaders
// created at specialize time (parent null / boot) can come up "open but
// empty" on some ART versions -- the dex cookie exists but findClass fails.
// Discarding those lets get_dexkit_loader retry later with a real parent
// (compose time: g_appClassLoader is set by then -- the proven-working
// flow on Android 8.x).
static bool probe_loader(JNIEnv *env, jobject loader, const char *cls,
                         const char *where) {
    jclass clCls = env->FindClass("java/lang/ClassLoader");
    jmethodID loadClass = clCls
        ? env->GetMethodID(clCls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;")
        : nullptr;
    if (clCls) env->DeleteLocalRef(clCls);
    if (!loadClass) {
        env->ExceptionClear();
        flog("helper: %s probe: loadClass method missing\n", where);
        return false;
    }
    jstring jName = env->NewStringUTF(cls);
    jclass c = (jclass)env->CallObjectMethod(loader, loadClass, jName);
    env->DeleteLocalRef(jName);
    if (!c || env->ExceptionCheck()) {
        flog_exc(env, where);
        env->ExceptionClear();
        return false;
    }
    env->DeleteLocalRef(c);
    return true;
}

// Cached accessor: creates the dexkit.dex loader at most once and returns a
// borrowed global ref (do not delete). One loader per process is a hard
// requirement: g_dexkit_dex_bytes must not resize after a loader exists,
// because its direct ByteBuffer points into that vector.
//
// Two-stage parent choice, both probe-verified:
//   1. g_appClassLoader -- exactly the historical behavior (null at
//      specialize time). Android 14/16 pass the probe with it, so those
//      devices take this path unchanged.
//   2. system classloader fallback -- reached ONLY where stage 1 failed the
//      probe. ART on Android 8.x builds a null-parent InMemoryDexClassLoader
//      that comes up "open but empty"; a real parent fixes it (the same
//      loader with the app parent already passes there at compose time).
// Same dex file both stages (resize to the identical size never reallocs,
// so the discarded stage-1 buffer never dangles).
static jobject get_dexkit_loader(JNIEnv *env) {
    if (g_dexkit_cl) return g_dexkit_cl;

    const char *anchor = "org.luckypray.dexkit.DexKitBridge";
    jobject cl = make_dexkit_loader(env, g_appClassLoader);
    if (cl) {
        if (probe_loader(env, cl, anchor, "dexkit loader probe")) {
            g_dexkit_cl = env->NewGlobalRef(cl);
            env->DeleteLocalRef(cl);
            return g_dexkit_cl;
        }
        flog("helper: dexkit loader probe failed -- discarding (parent=%p)\n",
             g_appClassLoader);
        env->DeleteLocalRef(cl);
    }

    jobject sys = get_system_class_loader(env);
    if (!sys) {
        flog("helper: system classloader unavailable -- no fallback parent\n");
        return nullptr;
    }
    flog("helper: retrying dexkit loader with system classloader parent=%p\n",
         sys);
    jobject cl2 = make_dexkit_loader(env, sys);
    env->DeleteLocalRef(sys);
    if (!cl2) return nullptr;
    if (!probe_loader(env, cl2, anchor, "dexkit loader probe (system parent)")) {
        flog("helper: dexkit loader probe failed -- discarding (system parent)\n");
        env->DeleteLocalRef(cl2);
        return nullptr;
    }
    g_dexkit_cl = env->NewGlobalRef(cl2);
    env->DeleteLocalRef(cl2);
    return g_dexkit_cl;
}

// DexKitBridge declares its natives as `private static native`. Loading the
// AAR's libdexkit.so with dlopen from our own code keeps the loader out of
// Java entirely (no System.load / System.loadLibrary call anywhere in the
// app), and RegisterNatives binds the methods so ART never needs to resolve
// them by symbol name against its own library list.
static void *g_dexkit_handle = nullptr;
static bool g_dexkit_handle_is_xdl = false;

static bool dlopen_dexkit() {
    if (g_dexkit_handle) return true;
    const std::string so_path = project_paths().libs + "/libdexkit.so";
    g_dexkit_handle = stage_and_open(so_path, "[dexkit] ", true,
                                     &g_dexkit_handle_is_xdl);
    if (!g_dexkit_handle) {
        flog("helper: could not open %s\n", so_path.c_str());
        return false;
    }
    flog("helper: dexkit handle kind=%s\n",
         g_dexkit_handle_is_xdl ? "xdl" : "dlopen");
    return true;
}

// Bind every `native static` method declared on DexKitBridge to the matching
// Java_<class>_<method> symbol inside the handle above. Names and signatures
// come from reflection, so this stays correct if DexKit adds an entry point.
static bool register_dexkit_natives(JNIEnv *env, jobject dexkitCl) {
    jclass clCls = env->FindClass("java/lang/ClassLoader");
    jmethodID loadClass = clCls
        ? env->GetMethodID(clCls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;")
        : nullptr;
    if (!loadClass) {
        env->ExceptionClear();
        flog("helper: ClassLoader.loadClass missing\n");
        return false;
    }
    jstring jName = env->NewStringUTF("org.luckypray.dexkit.DexKitBridge");
    jclass bridge = (jclass)env->CallObjectMethod(dexkitCl, loadClass, jName);
    env->DeleteLocalRef(jName);
    env->DeleteLocalRef(clCls);
    if (!bridge || env->ExceptionCheck()) {
        flog_exc(env, "dexkit loadClass DexKitBridge");
        env->ExceptionClear();
        flog("helper: DexKitBridge class not found\n");
        return false;
    }

    jclass clsCls = env->FindClass("java/lang/Class");
    jclass mthCls = env->FindClass("java/lang/reflect/Method");
    jclass modCls = env->FindClass("java/lang/reflect/Modifier");
    jmethodID getDeclaredMethods = env->GetMethodID(
        clsCls, "getDeclaredMethods", "()[Ljava/lang/reflect/Method;");
    jmethodID getModifiers = env->GetMethodID(mthCls, "getModifiers", "()I");
    jmethodID getName = env->GetMethodID(mthCls, "getName", "()Ljava/lang/String;");
    jmethodID isStaticM = env->GetStaticMethodID(modCls, "isStatic", "(I)Z");
    jmethodID isNativeM = env->GetStaticMethodID(modCls, "isNative", "(I)Z");
    env->DeleteLocalRef(clsCls);
    env->DeleteLocalRef(mthCls);
    if (!getDeclaredMethods || !getModifiers || !getName || !isStaticM ||
        !isNativeM) {
        env->ExceptionClear();
        env->DeleteLocalRef(modCls);
        flog("helper: reflect lookups for natives failed\n");
        env->DeleteLocalRef(bridge);
        return false;
    }

    jobjectArray methods =
        (jobjectArray)env->CallObjectMethod(bridge, getDeclaredMethods);
    if (!methods || env->ExceptionCheck()) {
        env->ExceptionClear();
        env->DeleteLocalRef(modCls);
        flog("helper: getDeclaredMethods failed\n");
        env->DeleteLocalRef(bridge);
        return false;
    }

    // Names/signatures live in stable vectors that are finished before any
    // JNINativeMethod pointer into them is taken; pushing into a vector while
    // holding c_str() of its elements dangles after reallocation.
    std::vector<std::string> names, sigs;
    std::vector<void *> addrs;
    int missing = 0;
    jsize n = env->GetArrayLength(methods);
    names.reserve((size_t)n);
    sigs.reserve((size_t)n);
    addrs.reserve((size_t)n);
    for (jsize i = 0; i < n; i++) {
        jobject m = env->GetObjectArrayElement(methods, i);
        if (!m) continue;

        bool usable = true;
        jint mods = env->CallIntMethod(m, getModifiers);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            usable = false;
        }
        if (usable && !env->CallStaticBooleanMethod(modCls, isStaticM, mods)) {
            usable = false;
        }
        if (usable && !env->CallStaticBooleanMethod(modCls, isNativeM, mods)) {
            usable = false;
        }
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            usable = false;
        }
        if (!usable) {
            env->DeleteLocalRef(m);
            continue;
        }

        std::string mname;
        jstring jmn = (jstring)env->CallObjectMethod(m, getName);
        if (jmn && !env->ExceptionCheck()) {
            const char *mn = env->GetStringUTFChars(jmn, nullptr);
            if (mn) {
                mname = mn;
                env->ReleaseStringUTFChars(jmn, mn);
            }
        }
        env->ExceptionClear();
        if (jmn) env->DeleteLocalRef(jmn);
        if (mname.empty()) {
            env->DeleteLocalRef(m);
            continue;
        }

        std::string sig;
        bool is_static = false;
        if (!sig_of_method(env, m, &sig, &is_static)) {
            flog("helper: no signature for %s\n", mname.c_str());
            env->DeleteLocalRef(m);
            continue;
        }

        std::string sym = "Java_org_luckypray_dexkit_DexKitBridge_" + mname;
        void *addr = g_dexkit_handle_is_xdl
            ? xdl_sym(g_dexkit_handle, sym.c_str(), nullptr)
            : dlsym(g_dexkit_handle, sym.c_str());
        if (!addr) {
            flog("helper: dlsym miss %s\n", sym.c_str());
            missing++;
            env->DeleteLocalRef(m);
            continue;
        }

        names.push_back(mname);
        sigs.push_back(sig);
        addrs.push_back(addr);
        env->DeleteLocalRef(m);
    }
    env->DeleteLocalRef(methods);
    env->DeleteLocalRef(modCls);

    std::vector<JNINativeMethod> table;
    table.reserve(names.size());
    for (size_t i = 0; i < names.size(); i++) {
        JNINativeMethod e;
        e.name = const_cast<char *>(names[i].c_str());
        e.signature = const_cast<char *>(sigs[i].c_str());
        e.fnPtr = addrs[i];
        table.push_back(e);
    }

    if (table.empty()) {
        flog("helper: no DexKit natives resolved (missing=%d)\n", missing);
        env->DeleteLocalRef(bridge);
        return false;
    }
    jint rc = env->RegisterNatives(bridge, table.data(), (jint)table.size());
    if (rc != JNI_OK) {
        flog("helper: RegisterNatives(DexKitBridge) failed rc=%d (%zu entries, "
             "%d unresolved)\n", (int)rc, table.size(), missing);
        if (env->ExceptionCheck()) {
            jthrowable th = env->ExceptionOccurred();
            env->ExceptionClear();
            jclass tcls = th ? env->GetObjectClass(th) : nullptr;
            jmethodID msgid = tcls
                ? env->GetMethodID(tcls, "getMessage", "()Ljava/lang/String;")
                : nullptr;
            jstring jm = (msgid && th)
                ? (jstring)env->CallObjectMethod(th, msgid) : nullptr;
            if (jm && !env->ExceptionCheck()) {
                const char *m = env->GetStringUTFChars(jm, nullptr);
                if (m) {
                    flog("helper: RegisterNatives exception: %s\n", m);
                    env->ReleaseStringUTFChars(jm, m);
                }
            } else {
                env->ExceptionClear();
            }
            if (jm) env->DeleteLocalRef(jm);
            if (tcls) env->DeleteLocalRef(tcls);
            if (th) env->DeleteLocalRef(th);
        }
        env->DeleteLocalRef(bridge);
        return false;
    }
    env->DeleteLocalRef(bridge);
    flog("helper: registered %zu DexKit natives (%d unresolved)\n",
         table.size(), missing);
    return missing == 0;
}

// Phase 1 of helper setup: helper dex + qzx.hlp.Hooker class + its natives.
// No DexKit work here (no dlopen, no DexKitBridge RegisterNatives), so it is
// safe to run as early as the pre-onCreate hook needs it. parentCl is the
// loader the helper parents through -- the dexkit loader normally, the app
// loader as fallback; borrowed, never deleted. Idempotent.
static bool hooker_setup(JNIEnv *env, jobject parentCl) {
    if (g_helper_ready) return true;
    if (!parentCl) {
        flog("helper: no parent class loader for helper loader\n");
        return false;
    }
    {
        jclass pc = env->GetObjectClass(parentCl);
        jmethodID gn = pc ? env->GetMethodID(pc, "getName", "()Ljava/lang/String;") : nullptr;
        jstring js = gn ? (jstring)env->CallObjectMethod(parentCl, gn) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); js = nullptr; }
        const char *pn = nullptr;
        if (js) pn = env->GetStringUTFChars(js, nullptr);
        flog("helper: hooker_setup parent=%s\n", pn ? pn : "?");
        if (js && pn) env->ReleaseStringUTFChars(js, pn);
        if (js) env->DeleteLocalRef(js);
        if (pc) env->DeleteLocalRef(pc);
    }

    jobject buf = env->NewDirectByteBuffer((void *)kHelperDex, (jlong)kHelperDexLen);
    jclass imdcl = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    if (!buf || !imdcl) {
        env->ExceptionClear();
        flog("helper: InMemoryDexClassLoader unavailable\n");
        return false;
    }
    jmethodID ctor = env->GetMethodID(imdcl, "<init>",
        "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    jobject helperCl = env->NewObject(imdcl, ctor, buf, parentCl);
    if (!helperCl || env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("helper: loader create fail\n");
        return false;
    }

    jclass clCls = env->FindClass("java/lang/ClassLoader");
    jmethodID loadClass = env->GetMethodID(clCls, "loadClass",
        "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring jname = env->NewStringUTF("qzx.hlp.Hooker");
    jclass hookerCls = (jclass)env->CallObjectMethod(helperCl, loadClass, jname);
    env->DeleteLocalRef(jname);
    if (!hookerCls || env->ExceptionCheck()) {
        flog_exc(env, "helper loadClass qzx.hlp.Hooker");
        env->ExceptionClear();
        flog("helper: Hooker class load fail\n");
        return false;
    }

    // Publish the helper loader for JB_findClass: parent chain =
    // dexkit loader (org.luckypray.dexkit.*, dexkit.dex) → app loader.
    if (!g_bridgeClassLoader)
        g_bridgeClassLoader = env->NewGlobalRef(helperCl);

    g_hooker_cls = (jclass)env->NewGlobalRef(hookerCls);

    jclass methodCls = env->FindClass("java/lang/reflect/Method");
    jclass classCls = env->FindClass("java/lang/Class");

    g_hooker_ctor = env->GetMethodID(g_hooker_cls, "<init>", "()V");
    g_hooker_backup_fid = env->GetFieldID(g_hooker_cls, "backup", "Ljava/lang/reflect/Method;");
    g_hooker_id_fid = env->GetFieldID(g_hooker_cls, "hookId", "I");
    g_hooker_static_fid = env->GetFieldID(g_hooker_cls, "isStatic", "Z");
    g_hooker_ret_fid = env->GetFieldID(g_hooker_cls, "returnType", "C");
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        g_hooker_ret_fid = nullptr;
    }
    jfieldID origFid = env->GetStaticFieldID(g_hooker_cls, "ORIG", "Ljava/lang/Object;");
    jobject origLocal = origFid ? env->GetStaticObjectField(g_hooker_cls, origFid) : nullptr;

    if (!g_hooker_ctor || !g_hooker_backup_fid || !g_hooker_id_fid ||
        !g_hooker_static_fid || !origLocal) {
        env->ExceptionClear();
        flog("helper: member lookup fail\n");
        return false;
    }
    g_orig_sentinel = env->NewGlobalRef(origLocal);
    env->DeleteLocalRef(origLocal);

    jmethodID cbMid = env->GetMethodID(g_hooker_cls, "callback",
        "([Ljava/lang/Object;)Ljava/lang/Object;");
    if (!cbMid) {
        env->ExceptionClear();
        flog("helper: callback method fail\n");
        return false;
    }
    jobject cbReflected = env->ToReflectedMethod(g_hooker_cls, cbMid, JNI_FALSE);
    if (!cbReflected || env->ExceptionCheck()) {
        env->ExceptionClear();
        flog("helper: ToReflectedMethod fail\n");
        return false;
    }
    g_callback_method = env->NewGlobalRef(cbReflected);
    env->DeleteLocalRef(cbReflected);

    g_method_invoke = env->GetMethodID(methodCls, "invoke",
        "(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");

    g_cgetDeclaredMethods = env->GetMethodID(classCls, "getDeclaredMethods",
        "()[Ljava/lang/reflect/Method;");
    g_cgetName = env->GetMethodID(classCls, "getName", "()Ljava/lang/String;");
    g_cgetSuperclass = env->GetMethodID(classCls, "getSuperclass", "()Ljava/lang/Class;");
    g_cgetInterfaces = env->GetMethodID(classCls, "getInterfaces", "()[Ljava/lang/Class;");
    g_mgetName = env->GetMethodID(methodCls, "getName", "()Ljava/lang/String;");
    g_mgetParameterTypes = env->GetMethodID(methodCls, "getParameterTypes", "()[Ljava/lang/Class;");
    g_mgetReturnType = env->GetMethodID(methodCls, "getReturnType", "()Ljava/lang/Class;");
    g_mgetModifiers = env->GetMethodID(methodCls, "getModifiers", "()I");
    if (!g_method_invoke || !g_cgetDeclaredMethods || !g_cgetName ||
        !g_cgetSuperclass || !g_cgetInterfaces || !g_mgetName ||
        !g_mgetParameterTypes || !g_mgetReturnType || !g_mgetModifiers) {
        env->ExceptionClear();
        flog("helper: boot method lookup fail\n");
        return false;
    }

    JNINativeMethod nativeMethod[] = {
        {const_cast<char *>("onCall"),
         const_cast<char *>("(I[Ljava/lang/Object;)Ljava/lang/Object;"),
         (void *)Hooker_onCall},
        {const_cast<char *>("hook"),
         const_cast<char *>(
             "(Ljava/lang/reflect/Method;Ljava/lang/Object;Ljava/lang/String;)I"),
         (void *)Hooker_hook},
        {const_cast<char *>("log"),
         const_cast<char *>("(Ljava/lang/String;)V"),
         (void *)Hooker_log},
    };
    if (env->RegisterNatives(g_hooker_cls, nativeMethod, 3) != JNI_OK) {
        env->ExceptionClear();
        flog("helper: RegisterNatives fail\n");
        return false;
    }

    env->DeleteLocalRef(hookerCls);
    env->DeleteLocalRef(helperCl);
    env->DeleteLocalRef(buf);
    // parentCl is borrowed (global or caller-owned) -- never deleted here.

    g_helper_ready = true;
    flog("helper runtime ready\n");
    return true;
}

// Phase 2 of helper setup: dexkit.dex loader (cached) + dlopen of
// libdexkit.so + RegisterNatives binding for DexKitBridge. Idempotent.
// Until this has run, org.luckypray.dexkit classes resolve but their natives
// are unbound (calling them would throw) -- the early hook path deliberately
// skips this phase because dlopen is the part some targets detect.
static bool dexkit_setup(JNIEnv *env) {
    if (g_dexkit_natives_registered) return true;
    jobject dexkitCl = get_dexkit_loader(env);
    if (!dexkitCl) {
        flog("helper: dexkit class loader unavailable\n");
        return false;
    }
    if (!dlopen_dexkit()) return false;
    // Bind DexKitBridge's natives to the handle opened above. Has to happen
    // before anything on the Java side calls into org.luckypray.dexkit.
    if (!register_dexkit_natives(env, dexkitCl)) {
        flog("helper: DexKit native binding failed\n");
        return false;
    }
    g_dexkit_natives_registered = true;
    flog("dexkit natives registered\n");
    return true;
}

// Full setup (late/worker path): loader chain = dexkit loader -> helper
// loader, then both phases. Idempotent across repeated calls.
static bool helper_setup(JNIEnv *env) {
    if (!dexkit_setup(env)) return false;
    jobject dexkitCl = get_dexkit_loader(env);
    if (!dexkitCl) return false;
    return hooker_setup(env, dexkitCl);
}

// =====================================================================
// Init / Shutdown
// =====================================================================

bool JB_init(JNIEnv *env) {
    if (!env) return false;
    typedef jint (*GetCreatedVMsFn)(JavaVM **, jsize, jsize *);
    GetCreatedVMsFn get_vms = (GetCreatedVMsFn)gj_sym("libart.so",
        "JNI_GetCreatedJavaVMs");
    jsize n = 0;
    if (!get_vms || get_vms(&g_vm, 1, &n) != JNI_OK || !g_vm || n == 0) {
        flog("JB_init: cannot get JavaVM\n");
        return false;
    }

    jclass at = env->FindClass("android/app/ActivityThread");
    if (!at) { env->ExceptionClear(); return false; }
    jmethodID curApp = env->GetStaticMethodID(at, "currentApplication",
        "()Landroid/app/Application;");
    if (!curApp) { env->ExceptionClear(); return false; }

    jobject cl = nullptr;
    for (int i = 0; i < 50 && !cl; i++) {
        jobject app = env->CallStaticObjectMethod(at, curApp);
        if (app) {
            jclass appCls = env->GetObjectClass(app);
            jmethodID getCl = env->GetMethodID(appCls, "getClassLoader",
                "()Ljava/lang/ClassLoader;");
            cl = env->CallObjectMethod(app, getCl);
            env->DeleteLocalRef(appCls);
            env->DeleteLocalRef(app);
        }
        env->ExceptionClear();
        if (!cl) usleep(100 * 1000);
    }
    if (!cl) {
        flog("JB_init: no app ClassLoader\n");
        return false;
    }
    // The early Application.onCreate hook may have set this already from
    // ActivityThread.mBoundApplication -- never replace it (the dexkit and
    // helper loaders parent through it).
    if (!g_appClassLoader) {
        g_appClassLoader = env->NewGlobalRef(cl);
        flog("JB_init: ClassLoader=%p lsplant_ready=%d\n", g_appClassLoader,
             gj_lsplant_ready() ? 1 : 0);
    } else {
        flog("JB_init: ClassLoader already set by early hook=%p (keep)\n",
             g_appClassLoader);
    }
    env->DeleteLocalRef(cl);

    helper_setup(env);
    return true;
}

jclass JB_hookerClass(void) { return g_hooker_cls; }
jobject JB_appClassLoader(void) { return g_appClassLoader; }

// =====================================================================
// Early Application.onCreate hook
// =====================================================================

// Class name reported by early_oncreate_cb. Assigned before the hook goes
// live, then only read (std::string keeps the storage alive).
static std::string g_early_cls;

// Step-1 probe: log that the trampoline actually fired, then run the
// original onCreate (return 0).
static int early_oncreate_cb(int, jobject thisObj, jobjectArray, jobject *) {
    const char *nm = g_early_cls.empty() ? "?" : g_early_cls.c_str();
    flog("onCreate hook fired cls=%s this=%p\n", nm, (void *)thisObj);
    LOGI("onCreate hook fired cls=%s", nm);
    return 0;
}

static std::string jstr_field(JNIEnv *env, jobject o, jfieldID f) {
    std::string out;
    if (!o || !f) return out;
    jstring s = (jstring)env->GetObjectField(o, f);
    env->ExceptionClear();
    if (!s) return out;
    const char *c = env->GetStringUTFChars(s, nullptr);
    if (c) {
        out = c;
        env->ReleaseStringUTFChars(s, c);
    }
    env->DeleteLocalRef(s);
    return out;
}

// Resolve the app's declared Application class name and its ClassLoader at
// runtime -- no hard-coded class names anywhere. Primary source:
// ActivityThread.currentActivityThread().mBoundApplication (AppBindData is
// assigned near the top of handleBindApplication, so it is readable during
// the provider-install window before callApplicationOnCreate) -> appInfo
// .className/.packageName + info(LoadedApk).getClassLoader(). Fallback:
// ActivityThread.currentApplication() -> runtime class name + getClassLoader
// (non-null only after makeApplication). Polls, because at injection time
// mBoundApplication may not be set yet. All refs created per iteration live
// in a PushLocalFrame; on success the loader escapes via PopLocalFrame's
// result slot. Every Get*ID/Call that can throw is followed by ExceptionClear.
static bool discover_application(JNIEnv *env, std::string *outName,
                                 jobject *outLoader) {
    jclass at = env->FindClass("android/app/ActivityThread");
    if (!at) {
        env->ExceptionClear();
        flog("early: ActivityThread not found\n");
        return false;
    }
    jmethodID curT = env->GetStaticMethodID(at, "currentActivityThread",
        "()Landroid/app/ActivityThread;");
    if (!curT) env->ExceptionClear();
    jmethodID curApp = env->GetStaticMethodID(at, "currentApplication",
        "()Landroid/app/Application;");
    if (!curApp) env->ExceptionClear();
    jclass classCls = env->FindClass("java/lang/Class");
    jmethodID cgetName = classCls
        ? env->GetMethodID(classCls, "getName", "()Ljava/lang/String;")
        : nullptr;
    if (!cgetName) env->ExceptionClear();
    if (classCls) env->DeleteLocalRef(classCls);
    if (!curT && !curApp) {
        flog("early: no ActivityThread entry points (hidden API denied?)\n");
        env->DeleteLocalRef(at);
        return false;
    }

    for (int i = 0; i < 1000; i++) {  // 5ms * 1000 = 5s cap
        if (env->PushLocalFrame(32) != 0) {
            env->ExceptionClear();
            break;
        }
        std::string name, pkg;
        jobject loader = nullptr;

        // ---- Primary: mBoundApplication ----
        if (curT) {
            jobject atObj = env->CallStaticObjectMethod(at, curT);
            env->ExceptionClear();
            if (atObj) {
                jfieldID mba = env->GetFieldID(at, "mBoundApplication",
                    "Landroid/app/ActivityThread$AppBindData;");
                if (!mba) env->ExceptionClear();  // hidden-API deny is plausible
                if (mba) {
                    jobject bind = env->GetObjectField(atObj, mba);
                    env->ExceptionClear();
                    if (bind) {
                        jclass bindCls = env->GetObjectClass(bind);
                        jfieldID aiF = bindCls
                            ? env->GetFieldID(bindCls, "appInfo",
                                "Landroid/content/pm/ApplicationInfo;")
                            : nullptr;
                        if (!aiF) env->ExceptionClear();
                        jfieldID infoF = bindCls
                            ? env->GetFieldID(bindCls, "info",
                                "Landroid/app/LoadedApk;")
                            : nullptr;
                        if (!infoF) env->ExceptionClear();
                        if (aiF) {  // ApplicationInfo: public fields
                            jobject ai = env->GetObjectField(bind, aiF);
                            env->ExceptionClear();
                            if (ai) {
                                jclass aiCls = env->GetObjectClass(ai);
                                jfieldID cnF = aiCls
                                    ? env->GetFieldID(aiCls, "className",
                                        "Ljava/lang/String;")
                                    : nullptr;
                                if (!cnF) env->ExceptionClear();
                                jfieldID pkF = aiCls
                                    ? env->GetFieldID(aiCls, "packageName",
                                        "Ljava/lang/String;")
                                    : nullptr;
                                if (!pkF) env->ExceptionClear();
                                name = jstr_field(env, ai, cnF);
                                pkg = jstr_field(env, ai, pkF);
                                if (aiCls) env->DeleteLocalRef(aiCls);
                                env->DeleteLocalRef(ai);
                            }
                        }
                        if (infoF) {  // LoadedApk.getClassLoader(): public
                            jobject info = env->GetObjectField(bind, infoF);
                            env->ExceptionClear();
                            if (info) {
                                jclass infoCls = env->GetObjectClass(info);
                                jmethodID getCl = infoCls
                                    ? env->GetMethodID(infoCls, "getClassLoader",
                                        "()Ljava/lang/ClassLoader;")
                                    : nullptr;
                                if (!getCl) env->ExceptionClear();
                                if (getCl) {
                                    loader = env->CallObjectMethod(info, getCl);
                                    env->ExceptionClear();
                                }
                                if (infoCls) env->DeleteLocalRef(infoCls);
                                env->DeleteLocalRef(info);
                            }
                        }
                        if (bindCls) env->DeleteLocalRef(bindCls);
                        env->DeleteLocalRef(bind);
                    }
                }
                env->DeleteLocalRef(atObj);
            }
        }

        // ApplicationInfo.className may be ".Foo" (relative to package).
        if (!name.empty() && name[0] == '.' && !pkg.empty()) name = pkg + name;

        // ---- Fallback: currentApplication (once makeApplication ran) ----
        if ((name.empty() || !loader) && curApp) {
            jobject app = env->CallStaticObjectMethod(at, curApp);
            env->ExceptionClear();
            if (app) {
                jclass rtc = env->GetObjectClass(app);  // java.lang.Class
                if (rtc) {
                    if (!loader) {
                        jmethodID gcl = env->GetMethodID(rtc, "getClassLoader",
                            "()Ljava/lang/ClassLoader;");
                        if (!gcl) env->ExceptionClear();
                        if (gcl) {
                            loader = env->CallObjectMethod(app, gcl);
                            env->ExceptionClear();
                        }
                    }
                    if (name.empty() && cgetName) {
                        jstring jn = (jstring)env->CallObjectMethod(rtc,
                            cgetName);
                        env->ExceptionClear();
                        if (jn) {
                            const char *c = env->GetStringUTFChars(jn, nullptr);
                            if (c) {
                                name = c;
                                env->ReleaseStringUTFChars(jn, c);
                            }
                            env->DeleteLocalRef(jn);
                        }
                    }
                    env->DeleteLocalRef(rtc);
                }
                env->DeleteLocalRef(app);
            }
        }

        if (!name.empty() && loader) {
            *outName = name;
            *outLoader = (jobject)env->PopLocalFrame(loader);
            env->DeleteLocalRef(at);
            return true;
        }
        env->PopLocalFrame(nullptr);
        usleep(5 * 1000);
    }

    flog("early: application discovery timed out\n");
    env->DeleteLocalRef(at);
    return false;
}

// Install a log-only hook on the discovered Application class's onCreate()V,
// called from the inject worker right after process init -- well before the
// worker's own JB_init. The worker thread has no JNIEnv, so get_env() above
// attaches it. Returns true only if the trampoline is live.
bool JB_early_app_oncreate(void) {
    if (!g_vm) {
        typedef jint (*GetCreatedVMsFn)(JavaVM **, jsize, jsize *);
        GetCreatedVMsFn get_vms = (GetCreatedVMsFn)gj_sym("libart.so",
            "JNI_GetCreatedJavaVMs");
        jsize n = 0;
        if (!get_vms || get_vms(&g_vm, 1, &n) != JNI_OK || !g_vm || n == 0) {
            flog("early: cannot get JavaVM\n");
            return false;
        }
    }
    JNIEnv *env = get_env();
    if (!env) {
        flog("early: no JNIEnv\n");
        return false;
    }
    if (!gj_lsplant_ready()) {
        flog("early: lsplant not ready\n");
        return false;
    }

    std::string clsName;
    jobject loader = nullptr;
    if (!discover_application(env, &clsName, &loader) || clsName.empty() ||
        !loader) {
        flog("early: application discovery failed\n");
        return false;
    }
    if (!g_appClassLoader) g_appClassLoader = env->NewGlobalRef(loader);
    env->DeleteLocalRef(loader);
    flog("early: app cls=%s loader=%p\n", clsName.c_str(),
         (void *)g_appClassLoader);

    // Helper loader parent: the dexkit.dex loader when the file is readable
    // (keeps the single chain helper -> dexkit -> app for the later
    // dexkit_setup), app loader as fallback so the hook still works.
    jobject parent = get_dexkit_loader(env);
    if (!parent) {
        flog("early: dexkit loader unavailable, helper parents on app loader\n");
        parent = g_appClassLoader;
    }
    if (!hooker_setup(env, parent)) {
        flog("early: hooker_setup failed\n");
        return false;
    }

    jclass appCls = JB_findClass(clsName.c_str());
    if (!appCls) {
        flog("early: class %s not loadable\n", clsName.c_str());
        return false;
    }

    bool is_static = false;
    jobject target =
        resolve_declared(env, appCls, "onCreate", "()V", &is_static);
    if (!target) {
        flog("early: onCreate()V not declared on %s\n", clsName.c_str());
        return false;
    }

    g_early_cls = clsName;
    int id = hook_install(env, target, is_static, "()V", early_oncreate_cb,
                          nullptr, nullptr, nullptr);
    env->DeleteLocalRef(target);
    if (id < 0) {
        flog("early: hook install failed for %s.onCreate\n", clsName.c_str());
        return false;
    }

    // Window diagnostic: non-null currentApplication here means makeApplication
    // already ran -- if the hook then never fires, we lost the race rather
    // than crashed.
    jobject app = nullptr;
    jclass at = env->FindClass("android/app/ActivityThread");
    if (at) {
        jmethodID curApp = env->GetStaticMethodID(at, "currentApplication",
            "()Landroid/app/Application;");
        if (curApp) {
            app = env->CallStaticObjectMethod(at, curApp);
            env->ExceptionClear();
        } else {
            env->ExceptionClear();
        }
        env->DeleteLocalRef(at);
    } else {
        env->ExceptionClear();
    }
    int app_present = app ? 1 : 0;
    if (app) env->DeleteLocalRef(app);

    flog("early: onCreate hook installed id=%d cls=%s static=%d "
         "app_present=%d\n",
         id, clsName.c_str(), is_static ? 1 : 0, app_present);
    LOGI("early: onCreate hook installed id=%d cls=%s static=%d "
         "app_present=%d",
         id, clsName.c_str(), is_static ? 1 : 0, app_present);
    return true;
}

// =====================================================================
// Early Instrumentation.callApplicationOnCreate hook (specialize-time)
// =====================================================================

// =====================================================================
// Step-1b probe: Instrumentation.callApplicationOnCreate hook
// =====================================================================

// ActivityThread.main, therefore deterministically before
// callApplicationOnCreate. Instance-method arg layout (Hooker_onCall):
// args[0] = receiver (Instrumentation), args[1] = the Application instance.
// Log-only; return 0 runs the original, which runs the app's onCreate.
static int inst_oncreate_cb(int, jobject thisObj, jobjectArray args,
                            jobject *) {
    JNIEnv *env = get_env();
    std::string cls = "?";
    jobject app = nullptr;
    jsize n = 0;
    if (env && args) {
        n = env->GetArrayLength(args);
        // Instance method: args[0] = receiver (Instrumentation), args[1] =
        // the Application parameter (Hooker.java callback convention).
        if (n > 1) app = env->GetObjectArrayElement(args, 1);
        if (app && g_cgetName) {
            jclass c = env->GetObjectClass(app);  // java.lang.Class object
            if (c) {
                // g_cgetName is Class#getName -- must be called ON the class
                // object, not resolved on app's own class (that looks for
                // Application.getName and throws NoSuchMethodError).
                jstring jn = (jstring)env->CallObjectMethod(c, g_cgetName);
                if (jn) {
                    const char *utf = env->GetStringUTFChars(jn, nullptr);
                    if (utf) {
                        cls = utf;
                        env->ReleaseStringUTFChars(jn, utf);
                    }
                    env->DeleteLocalRef(jn);
                } else if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                }
                env->DeleteLocalRef(c);
            }
        }
    }
    flog("inst-onCreate fired cls=%s n=%d instr=%p app=%p\n", cls.c_str(),
         (int)n, (void *)thisObj, (void *)app);
    LOGI("inst-onCreate fired cls=%s", cls.c_str());

    // ---- Step 2: everything that must run BEFORE app onCreate ----
    if (env && app) {
        // App ClassLoader from the live instance. The helper/dexkit chain
        // was created at specialize time (boot-rooted -- no app loader yet),
        // so app classes resolve through this loader (JB_findClass fallback,
        // billing's appCl parameter).
        if (!g_appClassLoader) {
            jclass ac = env->GetObjectClass(app);
            jmethodID gcl = ac
                ? env->GetMethodID(ac, "getClassLoader",
                                   "()Ljava/lang/ClassLoader;")
                : nullptr;
            if (!gcl) env->ExceptionClear();
            if (gcl) {
                jobject cl = env->CallObjectMethod(app, gcl);
                env->ExceptionClear();
                if (cl) {
                    g_appClassLoader = env->NewGlobalRef(cl);
                    flog("step2: app loader from instance=%p\n",
                         (void *)g_appClassLoader);
                    env->DeleteLocalRef(cl);
                }
            }
            if (ac) env->DeleteLocalRef(ac);
        }

        // dexkit init + billing + gum script + ready latch (3s cap) -- all
        // inside gum_run_sync_oncreate/JB_init, so the app's onCreate (and
        // the tc1.O/a0 boot chain) runs only after this returns.
        auto t0 = std::chrono::steady_clock::now();
        flog("step2: claiming gum on main thread\n");
        gum_start_thread_sanitizer();
        gum_run_sync_oncreate();
        long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
        flog("step2: gum path finished after %ld ms\n", ms);
        LOGI("step2: gum path finished after %ld ms", ms);

        env->DeleteLocalRef(app);
    }
    return 0;
}

// Called from postAppSpecialize (main.cpp) right after lsplant init, on the
// app's main thread, with the specialize JNIEnv. No discovery possible here
// (bindApplication has not run) -- the hook target is a boot-classpath
// framework method, and the loader chain is created now, rooted at boot:
// dexkit+helper classes resolve; app classes resolve later through
// g_appClassLoader (JB_findClass fallback + explicit parameters).
bool JB_early_instrumentation_hook(JNIEnv *env) {
    static bool done = false;
    if (done) return true;
    if (!env) return false;
    if (!g_vm) env->GetJavaVM(&g_vm);
    if (!gj_lsplant_ready()) {
        flog("early2: lsplant not ready\n");
        return false;
    }

    jobject dexkitCl = get_dexkit_loader(env);
    if (!dexkitCl) {
        flog("early2: dexkit loader unavailable\n");
        return false;
    }
    if (!hooker_setup(env, dexkitCl)) {
        flog("early2: hooker_setup failed\n");
        return false;
    }

    jclass inst = JB_findClass("android.app.Instrumentation");
    if (!inst) {
        flog("early2: Instrumentation not found\n");
        return false;
    }
    bool is_static = false;
    jobject m = resolve_declared(env, inst, "callApplicationOnCreate",
                                 "(Landroid/app/Application;)V", &is_static);
    if (!m) {
        flog("early2: callApplicationOnCreate not resolvable\n");
        return false;
    }
    int id = hook_install(env, m, is_static,
                          "(Landroid/app/Application;)V", inst_oncreate_cb,
                          nullptr, nullptr, nullptr);
    env->DeleteLocalRef(m);
    if (id < 0) {
        flog("early2: hook install failed\n");
        return false;
    }
    done = true;
    flog("early2: Instrumentation.callApplicationOnCreate hook installed "
         "id=%d static=%d\n",
         id, is_static ? 1 : 0);
    LOGI("early2: Instrumentation.callApplicationOnCreate hook installed "
         "id=%d",
         id);
    return true;
}

void JB_shutdown(void) {
    std::vector<std::shared_ptr<HookEntry>> entries_to_drop;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        JNIEnv *env = get_env();
        if (env) {
            for (auto ref : g_global_refs) env->DeleteGlobalRef(ref);
            if (g_hooker_cls) env->DeleteGlobalRef(g_hooker_cls);
            if (g_orig_sentinel) env->DeleteGlobalRef(g_orig_sentinel);
            if (g_callback_method) env->DeleteGlobalRef(g_callback_method);
            if (g_appClassLoader) env->DeleteGlobalRef(g_appClassLoader);
            if (g_bridgeClassLoader) env->DeleteGlobalRef(g_bridgeClassLoader);
        }
        for (int i = 0; i < kMaxHooks; i++) {
            if (g_slots[i].entry) {
                entries_to_drop.push_back(std::move(g_slots[i].entry));
            }
            g_slots[i].reserved = false;
        }
        g_hooker_cls = nullptr;
        g_orig_sentinel = nullptr;
        g_callback_method = nullptr;
        g_hooker_ret_fid = nullptr;
        g_helper_ready = false;
        g_global_refs.clear();
        g_appClassLoader = nullptr;
        g_bridgeClassLoader = nullptr;
    }
    // The class cache is guarded by g_class_mutex, not g_mutex.
    {
        std::lock_guard<std::mutex> lock(g_class_mutex);
        JNIEnv *env = get_env();
        if (env) {
            for (auto &[name, cls] : g_class_cache) env->DeleteGlobalRef(cls);
            if (g_java_lang_Class) env->DeleteGlobalRef(g_java_lang_Class);
        }
        g_java_lang_Class = nullptr;
        g_class_forName = nullptr;
        g_class_cache.clear();
        g_class_inflight.clear();
    }
    // Drop HookEntry refs outside g_mutex.
    entries_to_drop.clear();
}
