#ifndef GUMJS_JAVA_BRIDGE_H
#define GUMJS_JAVA_BRIDGE_H

#include <jni.h>
#include <cstdint>

// ---- Init ----
// Must be called once with a valid JNIEnv. Stores JavaVM for later,
// resolves the app ClassLoader, loads the hook helper and verifies
// the hook runtime (LSPlant) is ready.
bool JB_init(JNIEnv *env);

// Early Application.onCreate hook (step-1 probe). Discovers the app's
// Application class at runtime (ActivityThread, no hard-coded names), builds
// the helper runtime (dexkit loader + Hooker only, no DexKit natives), and
// hooks onCreate()V with a log-only C callback that runs the original.
// Attach-safe: may be called from a thread without a JNIEnv. Returns true if
// the hook was installed (it can still miss the window -- see the per-app debug
// log file).
bool JB_early_app_oncreate(void);

// Step-1b probe: hook android.app.Instrumentation.callApplicationOnCreate
// (boot classpath) synchronously from postAppSpecialize -- deterministically
// before the app's onCreate, unlike the discovery-based application hook
// which races the main thread. Log-only C callback, runs the original.
// Requires lsplant already initialized; sets JavaVM from the given env.
bool JB_early_instrumentation_hook(JNIEnv *env);

// Borrowed global refs owned by JB (valid after a successful JB_init; do not
// delete them). JB_hookerClass is qzx.hlp.Hooker, loaded by the helper loader.
jclass JB_hookerClass(void);
jobject JB_appClassLoader(void);

// ---- Class finding ----
// Uses app ClassLoader (Class.forName, no class initialization).
// Returns a cached global-ref jclass (owned by JB; do not delete),
// or nullptr if not found.
jclass JB_findClass(const char *dotName);

// ---- Method hooking ----
// C callback: return 0 to run the original (with the given args array,
// which you may mutate), return non-zero to use *outRet as the result
// (boxed object for primitives, nullptr for void).
// Inside the callback you may call JB_call* / field accessors /
// JB_callOriginal.
// Returns hook id (>=0) on success, -1 on failure.
typedef int (*JB_HookFn)(int hookId, jobject thisObj, jobjectArray args,
                         jobject *outRet);

int JB_hookMethod(jclass cls, const char *name, const char *sig, JB_HookFn cb);
int JB_hookConstructor(jclass cls, const char *sig, JB_HookFn cb);

// Variant for script-side hooks: jsFn is a script NativeCallback with the
// C signature `int fn(void *thisObj, void *argsArray, void *outRetSlot)` —
// returns 0 to run the original (argsArray may be mutated in place), or
// returns 1 after writing a boxed jobject (global ref, e.g. from jb_boxJson)
// to outRetSlot as the replacement result. The bridge consumes the global.
int JB_hookMethodJs(jclass cls, const char *name, const char *sig, void *jsFn);
int JB_hookConstructorJs(jclass cls, const char *sig, void *jsFn);

// Java-callback variant: hook an already-resolved java.lang.reflect.Method
// (the shape DexKit's MethodData.getMethodInstance returns) and dispatch to
// `handler.<cbName>(Object[] args)` — signature
// "([Ljava/lang/Object;)Ljava/lang/Object;". The handler returns
// qzx.hlp.Hooker.ORIG to run the original, or any other value (null included)
// to replace the result. Returns hook id (>=0) or -1.
int JB_hookReflectMethod(jobject target, jobject handler, const char *cbName);

// Unhook a previously installed hook (restores the original method).
bool JB_unhook(int hookId);

// Return-type JNI char ('V','Z','I',...,'L','[') of hookId, or 0 if unknown.
char JB_retTypeOf(int hookId);

// Call the original implementation of hookId with the boxed args array
// received in the callback (args[0] is `this` for instance methods).
// Returns the boxed result (local ref), or nullptr for void / on error.
jvalue JB_callOriginal(int hookId, jobjectArray args);

// ---- Method calling (safe inside and outside hooks) ----
// sig is the JNI signature e.g. "(Ljava/lang/String;I)V".
// Variadic args match JNI convention: jint/jlong/jfloat/jdouble/jobject.
// For void return, result is zeroed.
jvalue JB_callStatic(jclass cls, const char *name, const char *sig, ...);
jvalue JB_callVirtual(jobject obj, const char *name, const char *sig, ...);
jvalue JB_callNonVirtual(jobject obj, jclass cls, const char *name,
                         const char *sig, ...);
jobject JB_newObject(jclass cls, const char *sig, ...);

// ---- Field access ----
jvalue JB_getStaticField(jclass cls, const char *name, const char *sig);
void    JB_setStaticField(jclass cls, const char *name, const char *sig, jvalue v);
jvalue JB_getField(jobject obj, const char *name, const char *sig);
void    JB_setField(jobject obj, const char *name, const char *sig, jvalue v);

// ---- Object helpers ----
// Create/delete JNI global refs that JB tracks and frees at JB_shutdown.
jobject JB_newGlobal(jobject local);
void    JB_deleteGlobal(jobject global);

// String helpers
jstring JB_str(const char *utf8);
char   *JB_toCString(jstring s);  // malloc'd; caller frees

// ---- Shutdown ----
// Frees every tracked global ref and the resolved-class cache.
//
// Contract: only call this when JS/hook callbacks can no longer run. Hooks
// left installed keep their lsplant trampolines pointing at HookEntry objects
// this drops, so doing it while a script is live would leave each hooked
// method one call away from a use-after-free. Today nothing calls it (the
// process exits first); it exists for a future explicit teardown.
void JB_shutdown(void);

#endif  // GUMJS_JAVA_BRIDGE_H
