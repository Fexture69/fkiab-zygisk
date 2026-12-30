// JSON-facing API exports for the JS payload.
// Each jb_* function is extern "C" with default visibility so the
// QJS payload can reach it via Module.getExportByName + NativeFunction.
// JSON is produced with json-glib (JsonBuilder) and parsed with JsonParser.

#include <jni.h>
#include <dlfcn.h>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>
#include <mutex>

#include "frida-gumjs.h"

#include "java_bridge.h"
#include "json_util.h"
#include "log.h"
#include "util.h"

#define JB_EXPORT extern "C" __attribute__((visibility("default")))

// =====================================================================
// Small JSON helpers
// =====================================================================

struct JsonStr {
    char *p;
    ~JsonStr() { if (p) g_free(p); }
    JsonStr(JsonStr &&o) : p(o.p) { o.p = nullptr; }
    JsonStr(const JsonStr &) = delete;
    JsonStr &operator=(const JsonStr &) = delete;
    JsonStr &operator=(JsonStr &&o) { if (p) g_free(p); p = o.p; o.p = nullptr; return *this; }
    JsonStr() : p(nullptr) {}
};

static char *dup_cstr(const char *s) {
    return s ? g_strdup(s) : nullptr;
}

// =====================================================================
// Env / object access helpers (thin wrappers over java_bridge internals
// that we need but are not in the public header).
// =====================================================================

// We need raw JNIEnv access for JSON serialization. Reuse JB primitives
// where possible; for the rest we grab the env the same way JB does.

static JavaVM *g_vm = nullptr;
typedef jint (*GetCreatedVMsFn)(JavaVM **, jsize, jsize *);

static JNIEnv *jenv() {
    if (!g_vm) {
        GetCreatedVMsFn f = (GetCreatedVMsFn)gj_sym("libart.so",
            "JNI_GetCreatedJavaVMs");
        jsize n = 0;
        if (f && f(&g_vm, 1, &n) == JNI_OK && g_vm && n > 0) {
            // ok
        } else {
            g_vm = nullptr;
            return nullptr;
        }
    }
    JNIEnv *env = nullptr;
    g_vm->GetEnv((void **)&env, JNI_VERSION_1_6);
    if (!env) g_vm->AttachCurrentThread(&env, nullptr);
    return env;
}

// =====================================================================
// JSON value <-> JNI object conversion
// =====================================================================

// Serialize one jobject (already a local or global ref) to a JsonBuilder.
// hookId >= 0: we are serializing a hook callback arg (use its sig).
// For non-primitive, non-String objects: emit {"$h":"0x<ptr>"} as an owned
// global ref added to the tracked list (caller JS glue wraps + binds weak).
static void obj_to_json(JsonBuilder *b, jobject o, char expected /* 'L'/'['/prim */, JNIEnv *env);

static void emit_handle(JsonBuilder *b, jobject local, JNIEnv *env) {
    jobject g = JB_newGlobal(local);
    if (!g) {
        json_builder_add_null_value(b);
        return;
    }
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "$h");
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%p", (void *)g);
    json_builder_add_string_value(b, buf);
    json_builder_end_object(b);
}

static void obj_to_json(JsonBuilder *b, jobject o, char expected, JNIEnv *env) {
    if (!o) {
        json_builder_add_null_value(b);
        return;
    }
    if (expected == 'Z' || expected == 'B' || expected == 'C' ||
        expected == 'S' || expected == 'I' || expected == 'J' ||
        expected == 'F' || expected == 'D') {
        // Boxed primitive â€” unbox.
        jclass c = env->GetObjectClass(o);
        const char *mname = nullptr;
        const char *msig = nullptr;
        switch (expected) {
            case 'Z': mname = "booleanValue"; msig = "()Z"; break;
            case 'B': mname = "byteValue"; msig = "()B"; break;
            case 'C': mname = "charValue"; msig = "()C"; break;
            case 'S': mname = "shortValue"; msig = "()S"; break;
            case 'I': mname = "intValue"; msig = "()I"; break;
            case 'J': mname = "longValue"; msig = "()J"; break;
            case 'F': mname = "floatValue"; msig = "()F"; break;
            case 'D': mname = "doubleValue"; msig = "()D"; break;
        }
        jmethodID m = env->GetMethodID(c, mname, msig);
        env->DeleteLocalRef(c);
        if (!m) { env->ExceptionClear(); json_builder_add_null_value(b); return; }
        switch (expected) {
            case 'Z': json_builder_add_boolean_value(b, env->CallBooleanMethod(o, m)); break;
            case 'B': json_builder_add_int_value(b, env->CallByteMethod(o, m)); break;
            case 'C': json_builder_add_int_value(b, env->CallCharMethod(o, m)); break;
            case 'S': json_builder_add_int_value(b, env->CallShortMethod(o, m)); break;
            case 'I': json_builder_add_int_value(b, env->CallIntMethod(o, m)); break;
            case 'J': json_builder_add_int_value(b, (gint64)env->CallLongMethod(o, m)); break;
            case 'F': json_builder_add_double_value(b, env->CallFloatMethod(o, m)); break;
            case 'D': json_builder_add_double_value(b, env->CallDoubleMethod(o, m)); break;
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        return;
    }
    // L or [ : String â†’ JSON string; else handle.
    jclass c = env->GetObjectClass(o);
    jclass strCls = env->FindClass("java/lang/String");
    if (env->IsInstanceOf(o, strCls)) {
        jmethodID mid = env->GetMethodID(strCls, "getBytes", "()[B");
        jbyteArray ba = (jbyteArray)env->CallObjectMethod(o, mid);
        if (ba && !env->ExceptionCheck()) {
            jsize n = env->GetArrayLength(ba);
            jbyte *bytes = env->GetByteArrayElements(ba, nullptr);
            json_builder_add_string_value(b, std::string((char *)bytes, (size_t)n).c_str());
            env->ReleaseByteArrayElements(ba, bytes, JNI_ABORT);
        } else {
            env->ExceptionClear();
            json_builder_add_null_value(b);
        }
        if (ba) env->DeleteLocalRef(ba);
    } else {
        env->DeleteLocalRef(c);
        env->DeleteLocalRef(strCls);
        emit_handle(b, o, env);
        return;
    }
    env->DeleteLocalRef(c);
    env->DeleteLocalRef(strCls);
}

// Parse a JSON node into a boxed jobject given the expected JNI type char.
// *created is set to true when this function allocated a NEW tracked global
// (caller must JB_deleteGlobal after use, e.g. after SetObjectArrayElement),
// or false when the node was a {"$h"} handle returning an EXISTING global
// owned elsewhere (caller must NOT delete it).
// For 'L': JSON string â†’ new java.lang.String; {"$h"} â†’ that object; null â†’ null.
// For primitives: JSON number/bool â†’ boxed (always created).
static jobject json_to_boxed(JsonNode *node, char t, JNIEnv *env, bool *created) {
    if (created) *created = false;
    if (json_node_get_node_type(node) == JSON_NODE_NULL) return nullptr;

    if (t == 'L' || t == '[') {
        if (json_node_get_node_type(node) == JSON_NODE_OBJECT) {
            JsonObject *o = json_node_get_object(node);
            JsonNode *h = json_object_get_member(o, "$h");
            if (h && json_node_get_node_type(h) == JSON_NODE_VALUE) {
                const char *hs = json_node_get_string(h);
                if (hs) {
                    // Existing global owned by JS glue â€” do NOT mark created.
                    return (jobject)strtoull(hs, nullptr, 16);
                }
            }
            return nullptr;
        }
        if (json_node_get_node_type(node) == JSON_NODE_VALUE &&
            json_node_get_value_type(node) == G_TYPE_STRING) {
            const char *s = json_node_get_string(node);
            jstring js = env->NewStringUTF(s);
            jobject g = JB_newGlobal(js);
            env->DeleteLocalRef(js);
            if (created) *created = true;
            return g;
        }
        return nullptr;
    }

    // Primitive boxing.
    jvalue v = {};
    jobject local = nullptr;
    switch (t) {
        case 'Z': {
            v.z = json_node_get_boolean(node);
            jclass c = env->FindClass("java/lang/Boolean");
            jmethodID ctor = env->GetMethodID(c, "<init>", "(Z)V");
            local = env->NewObject(c, ctor, v.z);
            env->DeleteLocalRef(c);
            break;
        }
        case 'B': case 'S': case 'C': case 'I': {
            gint64 n = (gint64)json_node_get_int(node);
            v.i = (jint)n;
            const char *clsName = (t=='B')?"java/lang/Byte":(t=='S')?"java/lang/Short":(t=='C')?"java/lang/Character":"java/lang/Integer";
            const char *ctorSig = (t=='B')?"(B)V":(t=='S')?"(S)V":(t=='C')?"(C)V":"(I)V";
            jclass c = env->FindClass(clsName);
            jmethodID ctor = env->GetMethodID(c, "<init>", ctorSig);
            local = env->NewObject(c, ctor, v.i);
            env->DeleteLocalRef(c);
            break;
        }
        case 'J': {
            gint64 n = (gint64)json_node_get_int(node);
            jclass c = env->FindClass("java/lang/Long");
            jmethodID ctor = env->GetMethodID(c, "<init>", "(J)V");
            local = env->NewObject(c, ctor, (jlong)n);
            env->DeleteLocalRef(c);
            break;
        }
        case 'F': {
            double d = json_node_get_double(node);
            jclass c = env->FindClass("java/lang/Float");
            jmethodID ctor = env->GetMethodID(c, "<init>", "(F)V");
            local = env->NewObject(c, ctor, (jfloat)d);
            env->DeleteLocalRef(c);
            break;
        }
        case 'D': {
            double d = json_node_get_double(node);
            jclass c = env->FindClass("java/lang/Double");
            jmethodID ctor = env->GetMethodID(c, "<init>", "(D)V");
            local = env->NewObject(c, ctor, (jdouble)d);
            env->DeleteLocalRef(c);
            break;
        }
        default: return nullptr;
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); local = nullptr; }
    if (!local) return nullptr;
    jobject g = JB_newGlobal(local);
    env->DeleteLocalRef(local);
    if (created) *created = true;
    return g;
}

// Parse a JNI signature "(...)X" into per-position type chars.
// Handles multi-dimensional arrays (e.g. "[[I", "[[Ljava/lang/String;").
static bool sig_arg_types(const char *sig, std::vector<char> &out, char *ret_type = nullptr) {
    return fkiab::parse_sig_arg_types(sig, out, ret_type);
}

// =====================================================================
// Exports
// =====================================================================

JB_EXPORT void jb_freeStr(char *s) {
    if (s) g_free(s);
}

JB_EXPORT jclass jb_findClass(const char *dotName) {
    return JB_findClass(dotName);
}

JB_EXPORT void jb_release(jobject g) {
    // release_if_tracked is internal; JB_deleteGlobal also deletes the ref
    // and removes from tracking. Double-release safe: erase no-op, then
    // DeleteGlobalRef on already-deleted ref is a no-op with a warning.
    JB_deleteGlobal(g);
}

// Superclass dot-name for `dotName`, or "" for java.lang.Object / no super.
// bridge.js walks this chain so inherited instance fields resolve by name
// (jb_fieldsJson only reports declared fields; reads go through GetFieldID,
// which already searches supers).
JB_EXPORT char *jb_superclassName(const char *dotName) {
    JNIEnv *env = jenv();
    if (!env || !dotName) return dup_cstr("");
    jclass cls = JB_findClass(dotName);
    if (!cls) return dup_cstr("");
    jclass classCls = env->FindClass("java/lang/Class");
    if (!classCls) { env->ExceptionClear(); return dup_cstr(""); }
    jmethodID getSuperclass = env->GetMethodID(classCls, "getSuperclass",
                                               "()Ljava/lang/Class;");
    jmethodID getClassName = (getSuperclass && !env->ExceptionCheck())
        ? env->GetMethodID(classCls, "getName", "()Ljava/lang/String;")
        : nullptr;
    if (env->ExceptionCheck()) env->ExceptionClear();
    std::string out;
    if (getSuperclass && getClassName) {
        jobject sup = env->CallObjectMethod(cls, getSuperclass);
        if (!env->ExceptionCheck() && sup) {
            jstring jn = (jstring)env->CallObjectMethod(sup, getClassName);
            if (!env->ExceptionCheck() && jn) {
                const char *s = env->GetStringUTFChars(jn, nullptr);
                if (s) {
                    out = s;
                    for (auto &ch : out) if (ch == '/') ch = '.';
                    env->ReleaseStringUTFChars(jn, s);
                }
                env->DeleteLocalRef(jn);
            }
            env->DeleteLocalRef(sup);
        }
        env->ExceptionClear();
    }
    env->DeleteLocalRef(classCls);
    return dup_cstr(out.c_str());
}

// JNI IsSameObject on two tracked handles (Java.isMainThread, $isSameObject).
JB_EXPORT int jb_isSameObject(jobject a, jobject b) {
    JNIEnv *env = jenv();
    if (!env) return 0;
    return env->IsSameObject(a, b) ? 1 : 0;
}

// Clone a tracked global ref into a second tracked global ref
// (JObj.$clone / Java.retain). NewGlobalRef accepts global refs too.
JB_EXPORT jobject jb_newGlobalRef(jobject h) {
    if (!h) return nullptr;
    return JB_newGlobal(h);
}


// ---- methodsJson(dotName) â†’ JSON array of {name, sig, ret, static} ----
// Walks superclasses and interfaces breadth-first (own class first) so
// inherited members like List.size() are visible to JS, deduplicating by
// (name, sig) so overrides appear exactly once -- without dedup, a method
// declared on both a class and its interface would break single-overload
// resolution. Constructors are not inherited: <init> is emitted only for
// the requested class itself.
JB_EXPORT char *jb_methodsJson(const char *dotName) {
    JNIEnv *env = jenv();
    if (!env || !dotName) return dup_cstr("[]");

    jclass rootCls = JB_findClass(dotName);  // cached global; never delete
    if (!rootCls) return dup_cstr("[]");

    jclass classCls = env->FindClass("java/lang/Class");
    jmethodID getDeclaredMethods = env->GetMethodID(classCls, "getDeclaredMethods",
        "()[Ljava/lang/reflect/Method;");
    jmethodID cgetName = env->GetMethodID(classCls, "getName", "()Ljava/lang/String;");
    jmethodID getSuperclass = env->GetMethodID(classCls, "getSuperclass",
        "()Ljava/lang/Class;");
    jmethodID getInterfaces = env->GetMethodID(classCls, "getInterfaces",
        "()[Ljava/lang/Class;");
    jclass methodCls = env->FindClass("java/lang/reflect/Method");
    jmethodID mgetName = env->GetMethodID(methodCls, "getName", "()Ljava/lang/String;");
    jmethodID mgetParams = env->GetMethodID(methodCls, "getParameterTypes", "()[Ljava/lang/Class;");
    jmethodID mgetRet = env->GetMethodID(methodCls, "getReturnType", "()Ljava/lang/Class;");
    jmethodID mgetMods = env->GetMethodID(methodCls, "getModifiers", "()I");

    JsonBuilder *b = json_builder_new();
    json_builder_begin_array(b);

    std::vector<std::string> seenKeys;   // "name|sig" already emitted
    std::vector<std::string> scanned;    // class names already scanned
    std::vector<jclass> queue;           // pending classes; owned local refs
    queue.push_back((jclass)env->NewLocalRef(rootCls));

    for (size_t qi = 0; qi < queue.size(); qi++) {
        jclass cur = queue[qi];
        bool isRoot = env->IsSameObject(cur, rootCls);

        jstring jcn = (jstring)env->CallObjectMethod(cur, cgetName);
        const char *cn = (jcn && !env->ExceptionCheck())
            ? env->GetStringUTFChars(jcn, nullptr) : nullptr;
        if (env->ExceptionCheck()) env->ExceptionClear();
        bool dupClass = false;
        if (cn) {
            for (const auto &s : scanned) {
                if (s == cn) { dupClass = true; break; }
            }
            if (!dupClass) scanned.push_back(cn);
        }
        if (jcn) { if (cn) env->ReleaseStringUTFChars(jcn, cn); env->DeleteLocalRef(jcn); }
        if (dupClass) continue;

        jobjectArray methods = (jobjectArray)env->CallObjectMethod(cur, getDeclaredMethods);
        if (env->ExceptionCheck() || !methods) { env->ExceptionClear(); methods = nullptr; }
        if (methods) {
            jsize n = env->GetArrayLength(methods);
            for (jsize i = 0; i < n; i++) {
                jobject m = env->GetObjectArrayElement(methods, i);
                if (!m) continue;
                jstring jmn = (jstring)env->CallObjectMethod(m, mgetName);
                const char *mn = jmn ? env->GetStringUTFChars(jmn, nullptr) : "";
                jobjectArray params = (jobjectArray)env->CallObjectMethod(m, mgetParams);
                jclass retCls = (jclass)env->CallObjectMethod(m, mgetRet);
                jint mods = env->CallIntMethod(m, mgetMods);

                std::string sig = "(";
                if (params) {
                    jsize pn = env->GetArrayLength(params);
                    for (jsize pi = 0; pi < pn; pi++) {
                        jclass pc = (jclass)env->GetObjectArrayElement(params, pi);
                        jstring jpn = (jstring)env->CallObjectMethod(pc, cgetName);
                        const char *cn2 = jpn ? env->GetStringUTFChars(jpn, nullptr) : "";
                        // Build JNI descriptor from Java class name.
                        if (strcmp(cn2, "int") == 0) sig += "I";
                        else if (strcmp(cn2, "boolean") == 0) sig += "Z";
                        else if (strcmp(cn2, "long") == 0) sig += "J";
                        else if (strcmp(cn2, "float") == 0) sig += "F";
                        else if (strcmp(cn2, "double") == 0) sig += "D";
                        else if (strcmp(cn2, "short") == 0) sig += "S";
                        else if (strcmp(cn2, "byte") == 0) sig += "B";
                        else if (strcmp(cn2, "char") == 0) sig += "C";
                        else if (strcmp(cn2, "void") == 0) sig += "V";
                        else if (cn2[0] == '[') {
                            for (const char *q = cn2; *q; q++) sig += (*q=='.')?'/':*q;
                        } else {
                            sig += "L";
                            for (const char *q = cn2; *q; q++) sig += (*q=='.')?'/':*q;
                            sig += ";";
                        }
                        if (jpn) {
                            env->ReleaseStringUTFChars(jpn, cn2);
                            env->DeleteLocalRef(jpn);
                        }
                        env->DeleteLocalRef(pc);
                    }
                    env->DeleteLocalRef(params);
                }
                sig += ")";
                // Return type descriptor.
                if (retCls) {
                    jstring jrn = (jstring)env->CallObjectMethod(retCls, cgetName);
                    const char *rn = jrn ? env->GetStringUTFChars(jrn, nullptr) : "V";
                    if (strcmp(rn, "int") == 0) sig += "I";
                    else if (strcmp(rn, "boolean") == 0) sig += "Z";
                    else if (strcmp(rn, "long") == 0) sig += "J";
                    else if (strcmp(rn, "float") == 0) sig += "F";
                    else if (strcmp(rn, "double") == 0) sig += "D";
                    else if (strcmp(rn, "short") == 0) sig += "S";
                    else if (strcmp(rn, "byte") == 0) sig += "B";
                    else if (strcmp(rn, "char") == 0) sig += "C";
                    else if (strcmp(rn, "void") == 0) sig += "V";
                    else if (rn[0] == '[') {
                        for (const char *q = rn; *q; q++) sig += (*q=='.')?'/':*q;
                    } else {
                        sig += "L";
                        for (const char *q = rn; *q; q++) sig += (*q=='.')?'/':*q;
                        sig += ";";
                    }
                    if (jrn) {
                        env->ReleaseStringUTFChars(jrn, rn);
                        env->DeleteLocalRef(jrn);
                    }
                    env->DeleteLocalRef(retCls);
                } else {
                    sig += "V";
                }

                // <clinit> never; <init> only on the requested class.
                bool skip = strcmp(mn, "<clinit>") == 0 ||
                            (!isRoot && strcmp(mn, "<init>") == 0);
                if (!skip) {
                    std::string key = std::string(mn) + "|" + sig;
                    bool dup = false;
                    for (const auto &s : seenKeys) {
                        if (s == key) { dup = true; break; }
                    }
                    if (!dup) {
                        seenKeys.push_back(key);
                        json_builder_begin_object(b);
                        json_builder_set_member_name(b, "name");
                        json_builder_add_string_value(b, mn);
                        json_builder_set_member_name(b, "sig");
                        json_builder_add_string_value(b, sig.c_str());
                        json_builder_set_member_name(b, "static");
                        json_builder_add_boolean_value(b, (mods & 0x0008) != 0);
                        json_builder_end_object(b);
                    }
                }

                if (jmn) {
                    env->ReleaseStringUTFChars(jmn, mn);
                    env->DeleteLocalRef(jmn);
                }
                env->DeleteLocalRef(m);
            }
            env->DeleteLocalRef(methods);
        }

        // Enqueue superclass first, then interfaces (BFS, super chain
        // preferred for first-match dispatch order).
        jclass sup = (jclass)env->CallObjectMethod(cur, getSuperclass);
        if (env->ExceptionCheck()) { env->ExceptionClear(); sup = nullptr; }
        if (sup) queue.push_back(sup);
        jobjectArray ifaces = (jobjectArray)env->CallObjectMethod(cur, getInterfaces);
        if (env->ExceptionCheck()) { env->ExceptionClear(); ifaces = nullptr; }
        if (ifaces) {
            jsize fn = env->GetArrayLength(ifaces);
            for (jsize fi = 0; fi < fn; fi++) {
                jclass ic = (jclass)env->GetObjectArrayElement(ifaces, fi);
                if (ic) queue.push_back(ic);
            }
            env->DeleteLocalRef(ifaces);
        }
    }
    for (auto c : queue) env->DeleteLocalRef(c);

    json_builder_end_array(b);
    env->DeleteLocalRef(classCls);
    env->DeleteLocalRef(methodCls);

    JsonNode *root = json_builder_get_root(b);
    gchar *out = json_to_string(root, FALSE);
    json_node_free(root);
    g_object_unref(b);
    return out ? out : dup_cstr("[]");
}

// ---- fieldsJson(dotName) -> JSON array of {name, sig, static} ----
// Declared fields only (no supers): bridge.js walks the superclass chain with
// jb_superclassName() so inherited instance fields still resolve.
JB_EXPORT char *jb_fieldsJson(const char *dotName) {
    JNIEnv *env = jenv();
    if (!env || !dotName) return dup_cstr("[]");
    jclass cls = JB_findClass(dotName);
    if (!cls) return dup_cstr("[]");

    jclass classCls = env->FindClass("java/lang/Class");
    jmethodID getDeclaredFields = env->GetMethodID(classCls, "getDeclaredFields",
        "()[Ljava/lang/reflect/Field;");
    jmethodID cgetName = env->GetMethodID(classCls, "getName", "()Ljava/lang/String;");
    jclass fieldCls = env->FindClass("java/lang/reflect/Field");
    jmethodID fgetName = env->GetMethodID(fieldCls, "getName", "()Ljava/lang/String;");
    jmethodID fgetType = env->GetMethodID(fieldCls, "getType", "()Ljava/lang/Class;");
    jmethodID fgetMods = env->GetMethodID(fieldCls, "getModifiers", "()I");

    jobjectArray fields = (jobjectArray)env->CallObjectMethod(cls, getDeclaredFields);
    if (env->ExceptionCheck() || !fields) { env->ExceptionClear(); return dup_cstr("[]"); }

    JsonBuilder *b = json_builder_new();
    json_builder_begin_array(b);
    jsize n = env->GetArrayLength(fields);
    for (jsize i = 0; i < n; i++) {
        jobject f = env->GetObjectArrayElement(fields, i);
        if (!f) continue;
        jstring jfn = (jstring)env->CallObjectMethod(f, fgetName);
        const char *fn = jfn ? env->GetStringUTFChars(jfn, nullptr) : "";
        jclass tc = (jclass)env->CallObjectMethod(f, fgetType);
        jstring jtn = tc ? (jstring)env->CallObjectMethod(tc, cgetName) : nullptr;
        const char *tn = jtn ? env->GetStringUTFChars(jtn, nullptr) : "Ljava/lang/Object;";
        std::string sig;
        if (strcmp(tn, "int") == 0) sig = "I";
        else if (strcmp(tn, "boolean") == 0) sig = "Z";
        else if (strcmp(tn, "long") == 0) sig = "J";
        else if (strcmp(tn, "float") == 0) sig = "F";
        else if (strcmp(tn, "double") == 0) sig = "D";
        else if (strcmp(tn, "short") == 0) sig = "S";
        else if (strcmp(tn, "byte") == 0) sig = "B";
        else if (strcmp(tn, "char") == 0) sig = "C";
        else if (tn[0] == '[') {
            sig = tn;
            for (auto &ch : sig) if (ch == '.') ch = '/';
        } else {
            sig = "L";
            for (const char *q = tn; *q; q++) sig += (*q=='.')?'/':*q;
            sig += ";";
        }
        jint mods = env->CallIntMethod(f, fgetMods);

        json_builder_begin_object(b);
        json_builder_set_member_name(b, "name");
        json_builder_add_string_value(b, fn);
        json_builder_set_member_name(b, "sig");
        json_builder_add_string_value(b, sig.c_str());
        json_builder_set_member_name(b, "static");
        json_builder_add_boolean_value(b, (mods & 0x0008) != 0);
        json_builder_end_object(b);

        if (jfn) {
            env->ReleaseStringUTFChars(jfn, fn);
            env->DeleteLocalRef(jfn);
        }
        if (jtn) {
            env->ReleaseStringUTFChars(jtn, tn);
            env->DeleteLocalRef(jtn);
        }
        if (tc) env->DeleteLocalRef(tc);
        env->DeleteLocalRef(f);
    }
    json_builder_end_array(b);
    env->DeleteLocalRef(fields);
    env->DeleteLocalRef(classCls);
    env->DeleteLocalRef(fieldCls);

    JsonNode *root = json_builder_get_root(b);
    gchar *out = json_to_string(root, FALSE);
    json_node_free(root);
    g_object_unref(b);
    return out ? out : dup_cstr("[]");
}

// ---- hook install: pass a NativeCallback pointer as jsFn ----
JB_EXPORT int jb_hookMethodJs(jclass cls, const char *name, const char *sig, void *jsFn) {
    return JB_hookMethodJs(cls, name, sig, jsFn);
}

JB_EXPORT int jb_hookConstructorJs(jclass cls, const char *sig, void *jsFn) {
    return JB_hookConstructorJs(cls, sig, jsFn);
}

JB_EXPORT bool jb_unhook(int hookId) {
    return JB_unhook(hookId);
}

// ---- sigOf(hookId) â†’ JNI signature string ----
JB_EXPORT char *jb_sigOf(int hookId) {
    // We don't expose slot sig externally; recompute via a small JNI trick:
    // not stored in header. For now return nullptr â€” JS glue can track sigs
    // itself from the .overload() call site. (Kept for future use.)
    (void)hookId;
    return nullptr;
}

// ---- argsToJson(hookId, args) â†’ JSON array ----
// hookId is used to know static vs instance (args[0]=this).
// Each element serialized with its runtime type ('L'/'[' â†’ handle/String;
// boxed primitives unboxed via expected sig type â€” but we don't have the
// per-arg sig here without storing it; use runtime inspection instead).
JB_EXPORT char *jb_argsToJson(int hookId, jobjectArray args) {
    (void)hookId;
    JNIEnv *env = jenv();
    if (!env || !args) return dup_cstr("[]");

    if (env->PushLocalFrame(64) != 0) return dup_cstr("[]");

    jclass strCls   = env->FindClass("java/lang/String");
    jclass intCls   = env->FindClass("java/lang/Integer");
    jclass longCls  = env->FindClass("java/lang/Long");
    jclass boolCls  = env->FindClass("java/lang/Boolean");
    jclass doubleCls = env->FindClass("java/lang/Double");
    jclass floatCls = env->FindClass("java/lang/Float");
    jclass byteCls  = env->FindClass("java/lang/Byte");
    jclass shortCls = env->FindClass("java/lang/Short");
    jclass charCls  = env->FindClass("java/lang/Character");
    if (env->ExceptionCheck()) env->ExceptionClear();

    JsonBuilder *b = json_builder_new();
    json_builder_begin_array(b);
    jsize n = env->GetArrayLength(args);
    for (jsize i = 0; i < n; i++) {
        jobject a = env->GetObjectArrayElement(args, i);
        if (!a) {
            json_builder_add_null_value(b);
            continue;
        }
        // Runtime type inspection: String -> string; all 8 boxed primitive
        // wrapper types -> unboxed JSON primitives; else tracked {"$h"} handle.
        if (strCls && env->IsInstanceOf(a, strCls)) {
            obj_to_json(b, a, 'L', env);
        } else if (intCls && env->IsInstanceOf(a, intCls)) {
            obj_to_json(b, a, 'I', env);
        } else if (longCls && env->IsInstanceOf(a, longCls)) {
            obj_to_json(b, a, 'J', env);
        } else if (boolCls && env->IsInstanceOf(a, boolCls)) {
            obj_to_json(b, a, 'Z', env);
        } else if (doubleCls && env->IsInstanceOf(a, doubleCls)) {
            obj_to_json(b, a, 'D', env);
        } else if (floatCls && env->IsInstanceOf(a, floatCls)) {
            obj_to_json(b, a, 'F', env);
        } else if (byteCls && env->IsInstanceOf(a, byteCls)) {
            obj_to_json(b, a, 'B', env);
        } else if (shortCls && env->IsInstanceOf(a, shortCls)) {
            obj_to_json(b, a, 'S', env);
        } else if (charCls && env->IsInstanceOf(a, charCls)) {
            obj_to_json(b, a, 'C', env);
        } else {
            obj_to_json(b, a, 'L', env);  // handle
        }
        env->DeleteLocalRef(a);
    }
    json_builder_end_array(b);
    env->PopLocalFrame(nullptr);

    JsonNode *root = json_builder_get_root(b);
    gchar *out = json_to_string(root, FALSE);
    json_node_free(root);
    g_object_unref(b);
    return out ? out : dup_cstr("[]");
}

// ---- setArgJson(hookId, args, idx, json) â†’ mutate args[idx] in place ----
JB_EXPORT bool jb_setArgJson(int hookId, jobjectArray args, int idx,
                             char type, const char *json) {
    (void)hookId;
    JNIEnv *env = jenv();
    if (!env || !args || idx < 0 || !json) return false;
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, json, -1, nullptr)) {
        g_object_unref(p);
        return false;
    }
    JsonNode *root = json_parser_get_root(p);
    bool created = false;
    jobject boxed = json_to_boxed(root, type, env, &created);
    env->SetObjectArrayElement(args, (jsize)idx, boxed);
    // Array holds its own JNI reference; free only what we created
    // (a {"$h"} handle belongs to the JS glue).
    if (boxed && created) JB_deleteGlobal(boxed);
    if (env->ExceptionCheck()) { env->ExceptionClear(); g_object_unref(p); return false; }
    g_object_unref(p);
    return true;
}

// Forward declaration of dynamic JSON object serializer.
static std::string jobj_result(JNIEnv *env, jobject r);

// ---- callOriginalJson(hookId, args) -> JSON result ----
// Primitives as numbers/bools, Strings as JSON strings (arbitrary length,
// full RFC 8259 control-char escaping), other objects as {"$h"} (fresh owned
// global). Null for void / errors.
JB_EXPORT char *jb_callOriginalJson(int hookId, jobjectArray args) {
    JNIEnv *env = jenv();
    if (!env) return dup_cstr("null");
    char rt = JB_retTypeOf(hookId);
    jvalue r = JB_callOriginal(hookId, args);
    if (env->ExceptionCheck()) env->ExceptionClear();

    std::string result = "null";
    char num[64];
    switch (rt) {
        case 'V': result = "null"; break;
        case 'Z': result = r.z ? "true" : "false"; break;
        case 'B': snprintf(num, sizeof(num), "%d", (int)r.b); result = num; break;
        case 'C': snprintf(num, sizeof(num), "%d", (int)r.c); result = num; break;
        case 'S': snprintf(num, sizeof(num), "%d", (int)r.s); result = num; break;
        case 'I': snprintf(num, sizeof(num), "%d", (int)r.i); result = num; break;
        case 'J': snprintf(num, sizeof(num), "%lld", (long long)r.j); result = num; break;
        case 'F': result = fkiab::json_number_double((double)r.f); break;
        case 'D': result = fkiab::json_number_double(r.d); break;
        case 'L': case '[': {
            result = jobj_result(env, r.l);
            if (r.l) env->DeleteLocalRef(r.l);
            break;
        }
        default: result = "null"; break;
    }
    flog("callOriginalJson: hookId=%d rt=%c returning len=%zu\n", hookId, rt, result.size());
    return dup_cstr(result.c_str());
}

// ---- newArrayJson(componentDotName, elementsJson) â†’ global jobjectArray ----
// Java.array equivalent: builds a Java array whose component type is
// componentDotName ("java.lang.String", "int", ...). elementsJson is a JSON
// array of already-JS values (strings, numbers, bools, {"$h"} handles) boxed
// per the component's JNI type. Returns a NEW tracked global (JS glue releases
// via jb_release), or nullptr on error.
JB_EXPORT jobject jb_newArrayJson(const char *componentDotName,
                                  const char *elementsJson) {
    JNIEnv *env = jenv();
    if (!env || !componentDotName || !elementsJson) return nullptr;

    // Component JNI type char.
    char t;
    if (strcmp(componentDotName, "int") == 0) t = 'I';
    else if (strcmp(componentDotName, "boolean") == 0) t = 'Z';
    else if (strcmp(componentDotName, "long") == 0) t = 'J';
    else if (strcmp(componentDotName, "float") == 0) t = 'F';
    else if (strcmp(componentDotName, "double") == 0) t = 'D';
    else if (strcmp(componentDotName, "short") == 0) t = 'S';
    else if (strcmp(componentDotName, "byte") == 0) t = 'B';
    else if (strcmp(componentDotName, "char") == 0) t = 'C';
    else t = 'L';

    jclass compCls = nullptr;
    if (t == 'L') {
        compCls = JB_findClass(componentDotName);
        if (!compCls) {
            flog("newArrayJson: component class %s not found\n", componentDotName);
            return nullptr;
        }
    }

    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, elementsJson, -1, nullptr)) {
        g_object_unref(p);
        return nullptr;
    }
    JsonNode *root = json_parser_get_root(p);
    if (json_node_get_node_type(root) != JSON_NODE_ARRAY) {
        g_object_unref(p);
        return nullptr;
    }
    JsonArray *arr = json_node_get_array(root);
    gsize n = json_array_get_length(arr);

    jobjectArray local = nullptr;
    if (t == 'L') {
        local = env->NewObjectArray((jsize)n, compCls, nullptr);
        if (!local || env->ExceptionCheck()) {
            env->ExceptionClear();
            g_object_unref(p);
            return nullptr;
        }
        for (gsize i = 0; i < n; i++) {
            JsonNode *el = json_array_get_element(arr, (guint)i);
            bool created = false;
            jobject boxed = json_to_boxed(el, t, env, &created);
            if (env->ExceptionCheck()) { env->ExceptionClear(); boxed = nullptr; }
            if (boxed) {
                env->SetObjectArrayElement(local, (jsize)i, boxed);
                // Array holds its own reference; free only what we created.
                if (created) JB_deleteGlobal(boxed);
            }
            if (env->ExceptionCheck()) { env->ExceptionClear(); }
        }
    } else {
        // Primitive components must get a typed primitive array (int[], not
        // Integer[]) so the JNI call site sees the right argument type.
        switch (t) {
            case 'I': local = (jobjectArray)env->NewIntArray((jsize)n); break;
            case 'Z': local = (jobjectArray)env->NewBooleanArray((jsize)n); break;
            case 'J': local = (jobjectArray)env->NewLongArray((jsize)n); break;
            case 'F': local = (jobjectArray)env->NewFloatArray((jsize)n); break;
            case 'D': local = (jobjectArray)env->NewDoubleArray((jsize)n); break;
            case 'S': local = (jobjectArray)env->NewShortArray((jsize)n); break;
            case 'B': local = (jobjectArray)env->NewByteArray((jsize)n); break;
            case 'C': local = (jobjectArray)env->NewCharArray((jsize)n); break;
            default: break;
        }
        if (!local || env->ExceptionCheck()) {
            env->ExceptionClear();
            g_object_unref(p);
            return nullptr;
        }
        for (gsize i = 0; i < n; i++) {
            JsonNode *el = json_array_get_element(arr, (guint)i);
            if (!el || json_node_get_node_type(el) != JSON_NODE_VALUE) continue;
            switch (t) {
                case 'I': { jint v = (jint)json_node_get_double(el);
                            env->SetIntArrayRegion((jintArray)local, (jsize)i, 1, &v); break; }
                case 'Z': { jboolean v = json_node_get_boolean(el) ? JNI_TRUE : JNI_FALSE;
                            env->SetBooleanArrayRegion((jbooleanArray)local, (jsize)i, 1, &v); break; }
                case 'J': { jlong v = (jlong)json_node_get_int(el);
                            env->SetLongArrayRegion((jlongArray)local, (jsize)i, 1, &v); break; }
                case 'F': { jfloat v = (jfloat)json_node_get_double(el);
                            env->SetFloatArrayRegion((jfloatArray)local, (jsize)i, 1, &v); break; }
                case 'D': { jdouble v = json_node_get_double(el);
                            env->SetDoubleArrayRegion((jdoubleArray)local, (jsize)i, 1, &v); break; }
                case 'S': { jshort v = (jshort)json_node_get_double(el);
                            env->SetShortArrayRegion((jshortArray)local, (jsize)i, 1, &v); break; }
                case 'B': { jbyte v = (jbyte)json_node_get_double(el);
                            env->SetByteArrayRegion((jbyteArray)local, (jsize)i, 1, &v); break; }
                case 'C': { jchar v = (jchar)json_node_get_double(el);
                            env->SetCharArrayRegion((jcharArray)local, (jsize)i, 1, &v); break; }
                default: break;
            }
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                env->DeleteLocalRef(local);
                g_object_unref(p);
                return nullptr;
            }
        }
    }
    g_object_unref(p);

    jobject g = JB_newGlobal(local);
    env->DeleteLocalRef(local);
    flog("newArrayJson: %s[%zu] -> %p\n", componentDotName, n, (void *)g);
    return g;
}

// ---- boxJson(type, json) â†’ boxed global jobject (JS glue writes into out slot) ----
JB_EXPORT jobject jb_boxJson(char type, const char *json) {
    JNIEnv *env = jenv();
    if (!env || !json) return nullptr;
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, json, -1, nullptr)) {
        g_object_unref(p);
        return nullptr;
    }
    JsonNode *root = json_parser_get_root(p);
    bool created = false;
    jobject boxed = json_to_boxed(root, type, env, &created);
    if (boxed && !created) {
        // Input was a {"$h"} handle owned by JS glue. Duplicate it so the
        // native onCall consumption (release) does not kill the glue's ref.
        jobject local = env->NewLocalRef(boxed);
        boxed = JB_newGlobal(local);
        env->DeleteLocalRef(local);
    }
    g_object_unref(p);
    return boxed;  // new tracked global; JS glue puts in out slot, native consumes
}

// ---- Typed call wrappers (args as JSON array string) ----
// Each returns a JSON string: primitives as numbers/bools, strings as properly
// escaped arbitrary-length JSON strings, other objects as {"$h"}.

// RAII owner for parsed JSON arguments: releases ONLY the boxed globals newly
// created during parsing; {"$h"} handles belong to the JS glue.
struct ParsedArgs {
    std::vector<jobject> boxed;
    std::vector<bool> created;

    ~ParsedArgs() {
        for (size_t i = 0; i < boxed.size(); i++) {
            if (boxed[i] && i < created.size() && created[i]) {
                JB_deleteGlobal(boxed[i]);
            }
        }
    }
    ParsedArgs() = default;
    ParsedArgs(const ParsedArgs &) = delete;
    ParsedArgs &operator=(const ParsedArgs &) = delete;
};

static bool parse_args_array(const char *argsJson, const std::vector<char> &types,
                             JNIEnv *env, ParsedArgs &out) {
    out.boxed.clear();
    out.created.clear();
    if (!argsJson) return types.empty();
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, argsJson, -1, nullptr)) {
        g_object_unref(p);
        return false;
    }
    JsonNode *root = json_parser_get_root(p);
    if (!root || json_node_get_node_type(root) != JSON_NODE_ARRAY) {
        g_object_unref(p);
        return false;
    }
    JsonArray *arr = json_node_get_array(root);
    jsize n = (jsize)json_array_get_length(arr);
    if (n != (jsize)types.size()) {
        g_object_unref(p);
        return false;
    }
    out.boxed.resize((size_t)n, nullptr);
    out.created.resize((size_t)n, false);
    for (jsize i = 0; i < n; i++) {
        JsonNode *el = json_array_get_element(arr, (guint)i);
        bool created = false;
        out.boxed[(size_t)i] = json_to_boxed(el, types[(size_t)i], env, &created);
        out.created[(size_t)i] = created;
    }
    g_object_unref(p);
    return true;
}

static void unbox_jvalues(JNIEnv *env, const std::vector<char> &types,
                          const ParsedArgs &parsed, std::vector<jobject> &locals,
                          std::vector<jvalue> &jv) {
    const size_t n = types.size();
    locals.assign(n, nullptr);
    jv.assign(n, jvalue{});
    for (size_t i = 0; i < n; i++) {
        locals[i] = parsed.boxed[i] ? env->NewLocalRef(parsed.boxed[i]) : nullptr;
        char t = types[i];
        if (t == 'L' || t == '[') {
            jv[i].l = locals[i];
            continue;
        }
        if (!locals[i]) continue;
        jclass c = env->GetObjectClass(locals[i]);
        if (!c) { env->ExceptionClear(); continue; }
        switch (t) {
            case 'Z': jv[i].z = env->CallBooleanMethod(locals[i], env->GetMethodID(c, "booleanValue", "()Z")); break;
            case 'I': jv[i].i = env->CallIntMethod(locals[i], env->GetMethodID(c, "intValue", "()I")); break;
            case 'J': jv[i].j = env->CallLongMethod(locals[i], env->GetMethodID(c, "longValue", "()J")); break;
            case 'D': jv[i].d = env->CallDoubleMethod(locals[i], env->GetMethodID(c, "doubleValue", "()D")); break;
            case 'F': jv[i].f = env->CallFloatMethod(locals[i], env->GetMethodID(c, "floatValue", "()F")); break;
            case 'S': jv[i].s = env->CallShortMethod(locals[i], env->GetMethodID(c, "shortValue", "()S")); break;
            case 'B': jv[i].b = env->CallByteMethod(locals[i], env->GetMethodID(c, "byteValue", "()B")); break;
            case 'C': jv[i].c = env->CallCharMethod(locals[i], env->GetMethodID(c, "charValue", "()C")); break;
            default: break;
        }
        env->DeleteLocalRef(c);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
}

// Serialize a returned jobject into a dynamic JSON string: String -> fully
// escaped RFC 8259 JSON string (arbitrary length), other objects -> {"$h"}
// tracked global, null/exception -> "null".
// =====================================================================
// Java exception surfacing
// =====================================================================
//
// Every call entry point used to collapse a pending Java exception into the
// string "null", which is indistinguishable from a method that legitimately
// returned null. The bridge could not tell "it threw" from "it returned
// null", so on-device debugging was guesswork and a hook could not re-throw.
//
// These helpers produce an error envelope instead:
//   {"$err": {"class": "...", "message": "...", "$h": "0x<global>"}}
// where $h is a tracked global ref to the Throwable (so JS can inspect it or
// pass it back into Java) and class/message come from toString(), truncated to
// a sane length. bridge.js turns this into a JS Error with .$h attached.

// Take the pending exception (if any) and describe it as a JSON object body.
// Returns an empty string when no exception is pending. Consumes the exception.
static std::string exception_envelope(JNIEnv *env) {
    if (!env || !env->ExceptionCheck()) return std::string();

    jthrowable th = env->ExceptionOccurred();
    env->ExceptionClear();
    if (!th) return std::string();

    std::string cls = "java.lang.Throwable";
    std::string msg;
    jobject global = nullptr;

    // Localized/plain message via Throwable.getMessage(). Using toString()
    // here would prefix the class name, so a script doing
    // `err.javaClass + ': ' + err.message` would duplicate it.
    {
        jclass thCls = env->FindClass("java/lang/Throwable");
        jmethodID getMsg = thCls ? env->GetMethodID(thCls, "getMessage",
                              "()Ljava/lang/String;") : nullptr;
        jstring js = getMsg ? (jstring)env->CallObjectMethod(th, getMsg) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); js = nullptr; }
        if (js) {
            const char *s = env->GetStringUTFChars(js, nullptr);
            if (s) {
                msg.assign(s);
                env->ReleaseStringUTFChars(js, s);
            }
            env->DeleteLocalRef(js);
        }
        if (thCls) env->DeleteLocalRef(thCls);
    }

    // Simple class name via Throwable.getClass().getName().
    {
        jclass thCls = env->FindClass("java/lang/Throwable");
        jmethodID getClass = thCls ? env->GetMethodID(thCls, "getClass",
                                "()Ljava/lang/Class;") : nullptr;
        jobject c = getClass ? env->CallObjectMethod(th, getClass) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); c = nullptr; }
        if (c) {
            jclass clsCls = env->FindClass("java/lang/Class");
            jmethodID getName = clsCls ? env->GetMethodID(clsCls, "getName",
                                    "()Ljava/lang/String;") : nullptr;
            jstring js = getName ? (jstring)env->CallObjectMethod(c, getName) : nullptr;
            if (!env->ExceptionCheck() && js) {
                const char *s = env->GetStringUTFChars(js, nullptr);
                if (s) {
                    cls.assign(s);
                    env->ReleaseStringUTFChars(js, s);
                }
                env->DeleteLocalRef(js);
            }
            env->ExceptionClear();
            if (clsCls) env->DeleteLocalRef(clsCls);
            env->DeleteLocalRef(c);
        }
        if (thCls) env->DeleteLocalRef(thCls);
    }

    // Keep the Throwable alive for JS (inspect it, or re-throw it later).
    // Routed through JB_newGlobal so it is tracked: a script can then call
    // `err.$h.$dispose()` (jb_release) without the tracking list going stale.
    if (th) global = JB_newGlobal(th);

    // Bound the message so a pathological toString() cannot blow up the wire.
    const size_t kMaxMsg = 1024;
    if (msg.size() > kMaxMsg) {
        msg.resize(kMaxMsg);
        msg += "...";
    }

    std::string out = "{\"class\":";
    out += fkiab::json_escape_string(cls.c_str());
    out += ",\"message\":";
    out += fkiab::json_escape_string(msg.c_str());
    out += ",\"$h\":";
    if (global) {
        char hbuf[48];
        snprintf(hbuf, sizeof(hbuf), "\"0x%p\"", (void *)global);
        out += hbuf;
    } else {
        out += "null";
    }
    out += "}";

    env->DeleteLocalRef(th);
    return out;
}

// Wrap a successfully-produced value (raw JSON text) in the result envelope,
// or produce the error envelope if an exception was pending. `env` is cleared
// either way.
static std::string result_or_exception(JNIEnv *env, const std::string &value) {
    std::string err = exception_envelope(env);
    if (!err.empty()) {
        std::string out = "{\"ok\":false,\"error\":";
        out += err;
        out += "}";
        return out;
    }
    std::string out = "{\"ok\":true,\"value\":";
    out += value.empty() ? "null" : value;
    out += "}";
    return out;
}

static std::string jobj_result(JNIEnv *env, jobject r) {
    // Do NOT clear a pending exception here: the caller wraps the result with
    // result_or_exception(), which needs the throwable still pending to build
    // the error envelope. Returning "null" keeps the old "no value" shape for
    // the success path.
    if (env->ExceptionCheck()) return "null";
    if (!r) return "null";
    jclass strCls = env->FindClass("java/lang/String");
    std::string out = "null";
    if (strCls && env->IsInstanceOf(r, strCls)) {
        const char *s = env->GetStringUTFChars((jstring)r, nullptr);
        out = fkiab::json_escape_string(s ? s : "");
        if (s) env->ReleaseStringUTFChars((jstring)r, s);
    } else {
        jobject g = JB_newGlobal(r);
        if (g) {
            char hbuf[48];
            snprintf(hbuf, sizeof(hbuf), "{\"$h\":\"0x%p\"}", (void *)g);
            out = hbuf;
        }
    }
    if (strCls) env->DeleteLocalRef(strCls);
    return out;
}

JB_EXPORT char *jb_callStaticJson(jclass cls, const char *name, const char *sig,
                                  const char *argsJson) {
    flog("callStaticJson: cls=%p name=%s sig=%s args=%s\n",
         (void *)cls, name ? name : "(null)", sig ? sig : "(null)",
         argsJson ? argsJson : "(null)");
    JNIEnv *env = jenv();
    if (!env || !cls || !name || !sig) return dup_cstr("null");

    std::vector<char> types;
    char rt = 0;
    if (!sig_arg_types(sig, types, &rt)) {
        flog("callStaticJson: invalid sig %s\n", sig);
        return dup_cstr("null");
    }

    if (env->PushLocalFrame(64 + (jint)types.size() * 2) != 0) return dup_cstr("null");

    std::string result = "null";
    {
        ParsedArgs parsed;
        if (!parse_args_array(argsJson, types, env, parsed)) {
            flog("callStaticJson: parse_args_array failed (expected %zu args)\n", types.size());
            env->PopLocalFrame(nullptr);
            return dup_cstr("null");
        }

        std::vector<jobject> locals;
        std::vector<jvalue> jv;
        unbox_jvalues(env, types, parsed, locals, jv);

        jmethodID mid = env->GetStaticMethodID(cls, name, sig);
        flog("callStaticJson: mid=%p\n", (void *)mid);
        if (!mid) { env->ExceptionClear(); }

        if (mid) {
            const jvalue *jvp = jv.empty() ? nullptr : jv.data();
            char num[64];
            switch (rt) {
                case 'V':
                    env->CallStaticVoidMethodA(cls, mid, jvp);
                    result = "null";
                    break;
                case 'Z':
                    result = env->CallStaticBooleanMethodA(cls, mid, jvp) ? "true" : "false";
                    break;
                case 'I': {
                    jint rv = env->CallStaticIntMethodA(cls, mid, jvp);
                    flog("callStaticJson: CallStaticIntMethodA returned %d\n", (int)rv);
                    snprintf(num, sizeof(num), "%d", (int)rv);
                    result = num;
                    break;
                }
                case 'J':
                    snprintf(num, sizeof(num), "%lld", (long long)env->CallStaticLongMethodA(cls, mid, jvp));
                    result = num;
                    break;
                case 'D':
                    result = fkiab::json_number_double(env->CallStaticDoubleMethodA(cls, mid, jvp));
                    break;
                case 'F':
                    result = fkiab::json_number_double((double)env->CallStaticFloatMethodA(cls, mid, jvp));
                    break;
                case 'S':
                    snprintf(num, sizeof(num), "%d", (int)env->CallStaticShortMethodA(cls, mid, jvp));
                    result = num;
                    break;
                case 'B':
                    snprintf(num, sizeof(num), "%d", (int)env->CallStaticByteMethodA(cls, mid, jvp));
                    result = num;
                    break;
                case 'C':
                    snprintf(num, sizeof(num), "%d", (int)env->CallStaticCharMethodA(cls, mid, jvp));
                    result = num;
                    break;
                case 'L': case '[': {
                    jobject r = env->CallStaticObjectMethodA(cls, mid, jvp);
                    result = jobj_result(env, r);
                    if (r) env->DeleteLocalRef(r);
                    break;
                }
                default: result = "null"; break;
            }
        }
    }

    env->PopLocalFrame(nullptr);
    flog("callStaticJson: returning len=%zu\n", result.size());
    return dup_cstr(result_or_exception(env, result).c_str());
}

JB_EXPORT char *jb_callVirtualJson(jobject obj, const char *name, const char *sig,
                                   const char *argsJson) {
    JNIEnv *env = jenv();
    if (!env || !obj || !name || !sig) return dup_cstr("null");

    std::vector<char> types;
    char rt = 0;
    if (!sig_arg_types(sig, types, &rt)) {
        flog("callVirtualJson: invalid sig %s\n", sig);
        return dup_cstr("null");
    }

    if (env->PushLocalFrame(64 + (jint)types.size() * 2) != 0) return dup_cstr("null");

    std::string result = "null";
    {
        ParsedArgs parsed;
        if (!parse_args_array(argsJson, types, env, parsed)) {
            flog("callVirtualJson: parse_args_array failed (expected %zu args)\n", types.size());
            env->PopLocalFrame(nullptr);
            return dup_cstr("null");
        }

        jclass cls = env->GetObjectClass(obj);
        std::vector<jobject> locals;
        std::vector<jvalue> jv;
        unbox_jvalues(env, types, parsed, locals, jv);

        jmethodID mid = cls ? env->GetMethodID(cls, name, sig) : nullptr;
        if (!mid) env->ExceptionClear();

        if (mid) {
            const jvalue *jvp = jv.empty() ? nullptr : jv.data();
            char num[64];
            switch (rt) {
                case 'V': env->CallVoidMethodA(obj, mid, jvp); result = "null"; break;
                case 'Z': result = env->CallBooleanMethodA(obj, mid, jvp) ? "true" : "false"; break;
                case 'I': snprintf(num, sizeof(num), "%d", (int)env->CallIntMethodA(obj, mid, jvp)); result = num; break;
                case 'J': snprintf(num, sizeof(num), "%lld", (long long)env->CallLongMethodA(obj, mid, jvp)); result = num; break;
                case 'D': result = fkiab::json_number_double(env->CallDoubleMethodA(obj, mid, jvp)); break;
                case 'F': result = fkiab::json_number_double((double)env->CallFloatMethodA(obj, mid, jvp)); break;
                case 'S': snprintf(num, sizeof(num), "%d", (int)env->CallShortMethodA(obj, mid, jvp)); result = num; break;
                case 'B': snprintf(num, sizeof(num), "%d", (int)env->CallByteMethodA(obj, mid, jvp)); result = num; break;
                case 'C': snprintf(num, sizeof(num), "%d", (int)env->CallCharMethodA(obj, mid, jvp)); result = num; break;
                case 'L': case '[': {
                    jobject r = env->CallObjectMethodA(obj, mid, jvp);
                    result = jobj_result(env, r);
                    if (r) env->DeleteLocalRef(r);
                    break;
                }
                default: break;
            }
        }
        if (cls) env->DeleteLocalRef(cls);
    }

    env->PopLocalFrame(nullptr);
    return dup_cstr(result_or_exception(env, result).c_str());
}

JB_EXPORT char *jb_newObjectJson(jclass cls, const char *sig, const char *argsJson) {
    JNIEnv *env = jenv();
    if (!env || !cls || !sig) return dup_cstr("null");

    std::vector<char> types;
    if (!sig_arg_types(sig, types)) {
        flog("newObjectJson: invalid sig %s\n", sig);
        return dup_cstr("null");
    }

    if (env->PushLocalFrame(64 + (jint)types.size() * 2) != 0) return dup_cstr("null");

    std::string result = "null";
    {
        ParsedArgs parsed;
        if (!parse_args_array(argsJson, types, env, parsed)) {
            flog("newObjectJson: parse_args_array failed (expected %zu args)\n", types.size());
            env->PopLocalFrame(nullptr);
            return dup_cstr("null");
        }

        std::vector<jobject> locals;
        std::vector<jvalue> jv;
        unbox_jvalues(env, types, parsed, locals, jv);

        jmethodID ctor = env->GetMethodID(cls, "<init>", sig);
        if (!ctor) env->ExceptionClear();

        if (ctor) {
            const jvalue *jvp = jv.empty() ? nullptr : jv.data();
            jobject obj = env->NewObjectA(cls, ctor, jvp);
            if (env->ExceptionCheck() || !obj) {
                env->ExceptionClear();
                result = "null";
            } else {
                jobject g = JB_newGlobal(obj);
                if (g) {
                    char hbuf[48];
                    snprintf(hbuf, sizeof(hbuf), "{\"$h\":\"0x%p\"}", (void *)g);
                    result = hbuf;
                }
                env->DeleteLocalRef(obj);
            }
        }
    }

    env->PopLocalFrame(nullptr);
    return dup_cstr(result_or_exception(env, result).c_str());
}

// ---- Field JSON access ----
JB_EXPORT char *jb_getFieldJson(jobject obj, const char *name, const char *sig) {
    JNIEnv *env = jenv();
    if (!env || !obj || !name || !sig) return dup_cstr("null");
    jclass cls = env->GetObjectClass(obj);
    jfieldID fid = env->GetFieldID(cls, name, sig);
    if (!fid) { env->ExceptionClear(); env->DeleteLocalRef(cls); return dup_cstr("null"); }
    std::string result = "null";
    char num[64];
    char t = sig[0];
    switch (t) {
        case 'Z': result = env->GetBooleanField(obj, fid) ? "true" : "false"; break;
        case 'I': snprintf(num, sizeof(num), "%d", (int)env->GetIntField(obj, fid)); result = num; break;
        case 'J': snprintf(num, sizeof(num), "%lld", (long long)env->GetLongField(obj, fid)); result = num; break;
        case 'D': result = fkiab::json_number_double(env->GetDoubleField(obj, fid)); break;
        case 'F': result = fkiab::json_number_double((double)env->GetFloatField(obj, fid)); break;
        case 'S': snprintf(num, sizeof(num), "%d", (int)env->GetShortField(obj, fid)); result = num; break;
        case 'B': snprintf(num, sizeof(num), "%d", (int)env->GetByteField(obj, fid)); result = num; break;
        case 'C': snprintf(num, sizeof(num), "%d", (int)env->GetCharField(obj, fid)); result = num; break;
        default: {
            jobject r = env->GetObjectField(obj, fid);
            result = jobj_result(env, r);
            if (r) env->DeleteLocalRef(r);
            break;
        }
    }
    // A pending exception is left pending for result_or_exception() below.
    env->DeleteLocalRef(cls);
    return dup_cstr(result_or_exception(env, result).c_str());
}

JB_EXPORT bool jb_setFieldJson(jobject obj, const char *name, const char *sig,
                               const char *json) {
    JNIEnv *env = jenv();
    if (!env || !obj || !name || !sig || !json) return false;
    jclass cls = env->GetObjectClass(obj);
    jfieldID fid = env->GetFieldID(cls, name, sig);
    if (!fid) { env->ExceptionClear(); env->DeleteLocalRef(cls); return false; }
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, json, -1, nullptr)) { g_object_unref(p); env->DeleteLocalRef(cls); return false; }
    JsonNode *root = json_parser_get_root(p);
    char t = sig[0];
    if (t == 'Z') env->SetBooleanField(obj, fid, json_node_get_boolean(root));
    else if (t == 'I') env->SetIntField(obj, fid, (jint)json_node_get_int(root));
    else if (t == 'J') env->SetLongField(obj, fid, (jlong)json_node_get_int(root));
    else if (t == 'D') env->SetDoubleField(obj, fid, json_node_get_double(root));
    else if (t == 'F') env->SetFloatField(obj, fid, (jfloat)json_node_get_double(root));
    else if (t == 'S') env->SetShortField(obj, fid, (jshort)json_node_get_int(root));
    else if (t == 'B') env->SetByteField(obj, fid, (jbyte)json_node_get_int(root));
    else if (t == 'C') env->SetCharField(obj, fid, (jchar)json_node_get_int(root));
    else {
        bool created = false;
        jobject v = json_to_boxed(root, t, env, &created);
        env->SetObjectField(obj, fid, v);
        if (v && created) JB_deleteGlobal(v);
    }
    g_object_unref(p);
    if (env->ExceptionCheck()) {
        // A wrong-type object (or a final field) raises here; the JS field
        // setter turns false into a thrown Error, so report it honestly.
        env->ExceptionClear();
        env->DeleteLocalRef(cls);
        return false;
    }
    env->DeleteLocalRef(cls);
    return true;
}

JB_EXPORT char *jb_getStaticFieldJson(jclass cls, const char *name, const char *sig) {
    JNIEnv *env = jenv();
    if (!env || !cls || !name || !sig) return dup_cstr("null");
    jfieldID fid = env->GetStaticFieldID(cls, name, sig);
    if (!fid) { env->ExceptionClear(); return dup_cstr("null"); }
    std::string result = "null";
    char num[64];
    char t = sig[0];
    switch (t) {
        case 'Z': result = env->GetStaticBooleanField(cls, fid) ? "true" : "false"; break;
        case 'I': snprintf(num, sizeof(num), "%d", (int)env->GetStaticIntField(cls, fid)); result = num; break;
        case 'J': snprintf(num, sizeof(num), "%lld", (long long)env->GetStaticLongField(cls, fid)); result = num; break;
        case 'D': result = fkiab::json_number_double(env->GetStaticDoubleField(cls, fid)); break;
        case 'F': result = fkiab::json_number_double((double)env->GetStaticFloatField(cls, fid)); break;
        case 'S': snprintf(num, sizeof(num), "%d", (int)env->GetStaticShortField(cls, fid)); result = num; break;
        case 'B': snprintf(num, sizeof(num), "%d", (int)env->GetStaticByteField(cls, fid)); result = num; break;
        case 'C': snprintf(num, sizeof(num), "%d", (int)env->GetStaticCharField(cls, fid)); result = num; break;
        default: {
            jobject r = env->GetStaticObjectField(cls, fid);
            result = jobj_result(env, r);
            if (r) env->DeleteLocalRef(r);
            break;
        }
    }
    // A pending exception is left pending for result_or_exception() below.
    return dup_cstr(result_or_exception(env, result).c_str());
}

JB_EXPORT bool jb_setStaticFieldJson(jclass cls, const char *name, const char *sig,
                                     const char *json) {
    JNIEnv *env = jenv();
    if (!env || !cls || !sig || !json) return false;
    jfieldID fid = env->GetStaticFieldID(cls, name, sig);
    if (!fid) { env->ExceptionClear(); return false; }
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, json, -1, nullptr)) { g_object_unref(p); return false; }
    JsonNode *root = json_parser_get_root(p);
    char t = sig[0];
    if (t == 'Z') env->SetStaticBooleanField(cls, fid, json_node_get_boolean(root));
    else if (t == 'I') env->SetStaticIntField(cls, fid, (jint)json_node_get_int(root));
    else if (t == 'J') env->SetStaticLongField(cls, fid, (jlong)json_node_get_int(root));
    else if (t == 'D') env->SetStaticDoubleField(cls, fid, json_node_get_double(root));
    else if (t == 'F') env->SetStaticFloatField(cls, fid, (jfloat)json_node_get_double(root));
    else if (t == 'S') env->SetStaticShortField(cls, fid, (jshort)json_node_get_int(root));
    else if (t == 'B') env->SetStaticByteField(cls, fid, (jbyte)json_node_get_int(root));
    else if (t == 'C') env->SetStaticCharField(cls, fid, (jchar)json_node_get_int(root));
    else {
        bool created = false;
        jobject v = json_to_boxed(root, t, env, &created);
        env->SetStaticObjectField(cls, fid, v);
        if (v && created) JB_deleteGlobal(v);
    }
    g_object_unref(p);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return true;
}

// ---- Array element access ------------------------------------------------
//
// Java.array() produced a handle you could pass as an argument but not index.
// These three make it behave like an array: length, read, write.
//
// The component type is never restated by the caller. `Class.getName()` on an
// array yields the JNI-ish descriptor ("[I", "[Ljava.lang.String;"), and its
// second character is exactly the type code the JNI region calls need. That
// one reflective call is cached per array class, because indexing inside a
// loop would otherwise pay FindClass + GetMethodID on every element.

namespace {

struct ArrayClassInfo {
    char component = 0;   // 'I', 'Z', 'L', '[' ... ; 0 when not an array
    bool isArray = false;
};

// Cache keyed by a global ref to the array class, matched with IsSameObject
// rather than pointer equality: ART may hand out a different global-ref value
// for the same class on each NewGlobalRef, so a pointer-keyed map would never
// hit. The number of distinct array classes a process uses is small and
// bounded by the app's own types, so a linear scan is effectively free and the
// entries live for the process lifetime.
struct ArrayClassEntry {
    jclass gcls;
    ArrayClassInfo info;
};

std::mutex g_array_cls_mutex;
std::vector<ArrayClassEntry> g_array_cls_cache;

// Resolve (and cache) the component type code for `arr`'s class. Returns
// isArray=false for anything that is not an array. Never leaves an exception
// pending.
ArrayClassInfo array_class_info(JNIEnv *env, jobject arr) {
    ArrayClassInfo info;
    jclass cls = env->GetObjectClass(arr);
    if (!cls) { env->ExceptionClear(); return info; }

    {
        std::lock_guard<std::mutex> lock(g_array_cls_mutex);
        for (const auto &e : g_array_cls_cache) {
            if (env->IsSameObject(e.gcls, cls)) {
                info = e.info;
                env->DeleteLocalRef(cls);
                return info;
            }
        }
    }

    // Class.getName() only; no isArray() probe needed. A non-array class name
    // never starts with '[', which is the same test the JVM uses.
    jclass classCls = env->FindClass("java/lang/Class");
    jmethodID getName = classCls ? env->GetMethodID(classCls, "getName",
                              "()Ljava/lang/String;") : nullptr;
    jstring js = getName ? (jstring)env->CallObjectMethod(cls, getName) : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); js = nullptr; }
    if (js) {
        const char *s = env->GetStringUTFChars(js, nullptr);
        if (s) {
            if (s[0] == '[' && s[1] != '\0') {
                info.isArray = true;
                info.component = s[1];
            }
            env->ReleaseStringUTFChars(js, s);
        }
        env->DeleteLocalRef(js);
    }
    if (classCls) env->DeleteLocalRef(classCls);

    if (info.isArray) {
        jclass key = (jclass)JB_newGlobal(cls);
        if (key) {
            std::lock_guard<std::mutex> lock(g_array_cls_mutex);
            g_array_cls_cache.push_back({key, info});
        }
    }
    env->DeleteLocalRef(cls);
    return info;
}

// One element as JSON. `t` is the component code from array_class_info.
std::string array_element_json(JNIEnv *env, jobject arr, jint idx, char t) {
    char num[64];
    switch (t) {
        case 'I': { jint v = 0; env->GetIntArrayRegion((jintArray)arr, idx, 1, &v);
                    snprintf(num, sizeof(num), "%d", (int)v); return num; }
        case 'Z': { jboolean v = 0; env->GetBooleanArrayRegion((jbooleanArray)arr, idx, 1, &v);
                    return v ? "true" : "false"; }
        case 'B': { jbyte v = 0; env->GetByteArrayRegion((jbyteArray)arr, idx, 1, &v);
                    snprintf(num, sizeof(num), "%d", (int)v); return num; }
        case 'S': { jshort v = 0; env->GetShortArrayRegion((jshortArray)arr, idx, 1, &v);
                    snprintf(num, sizeof(num), "%d", (int)v); return num; }
        case 'C': { jchar v = 0; env->GetCharArrayRegion((jcharArray)arr, idx, 1, &v);
                    snprintf(num, sizeof(num), "%d", (int)v); return num; }
        case 'J': { jlong v = 0; env->GetLongArrayRegion((jlongArray)arr, idx, 1, &v);
                    snprintf(num, sizeof(num), "%lld", (long long)v); return num; }
        case 'F': { jfloat v = 0; env->GetFloatArrayRegion((jfloatArray)arr, idx, 1, &v);
                    return fkiab::json_number_double((double)v); }
        case 'D': { jdouble v = 0; env->GetDoubleArrayRegion((jdoubleArray)arr, idx, 1, &v);
                    return fkiab::json_number_double(v); }
        default: {
            jobject v = env->GetObjectArrayElement((jobjectArray)arr, idx);
            std::string out = jobj_result(env, v);
            if (v) env->DeleteLocalRef(v);
            return out;
        }
    }
}

// JSON -> one array element. `createdOut` receives a tracked global ref that
// json_to_boxed minted for an object element, or nullptr when the element came
// from an existing JS handle (which stays JS-owned). The caller releases it
// after the store, since the array holds its own reference.
bool set_array_element(JNIEnv *env, jobject arr, jint idx, char t,
                      JsonNode *root, jobject *createdOut) {
    *createdOut = nullptr;
    switch (t) {
        case 'I': { jint v = (jint)json_node_get_double(root);
                    env->SetIntArrayRegion((jintArray)arr, idx, 1, &v); return true; }
        case 'Z': { jboolean v = json_node_get_boolean(root) ? JNI_TRUE : JNI_FALSE;
                    env->SetBooleanArrayRegion((jbooleanArray)arr, idx, 1, &v); return true; }
        case 'B': { jbyte v = (jbyte)json_node_get_double(root);
                    env->SetByteArrayRegion((jbyteArray)arr, idx, 1, &v); return true; }
        case 'S': { jshort v = (jshort)json_node_get_double(root);
                    env->SetShortArrayRegion((jshortArray)arr, idx, 1, &v); return true; }
        case 'C': { jchar v = (jchar)json_node_get_double(root);
                    env->SetCharArrayRegion((jcharArray)arr, idx, 1, &v); return true; }
        case 'J': { jlong v = (jlong)json_node_get_int(root);
                    env->SetLongArrayRegion((jlongArray)arr, idx, 1, &v); return true; }
        case 'F': { jfloat v = (jfloat)json_node_get_double(root);
                    env->SetFloatArrayRegion((jfloatArray)arr, idx, 1, &v); return true; }
        case 'D': { jdouble v = json_node_get_double(root);
                    env->SetDoubleArrayRegion((jdoubleArray)arr, idx, 1, &v); return true; }
        default: {
            bool created = false;
            jobject v = json_to_boxed(root, 'L', env, &created);
            if (created) *createdOut = v;
            env->SetObjectArrayElement((jobjectArray)arr, idx, v);
            return true;
        }
    }
}

std::string array_index_error(int idx, int length) {
    std::string out = "{\"ok\":false,\"error\":{\"class\":";
    out += fkiab::json_escape_string("java.lang.ArrayIndexOutOfBoundsException");
    out += ",\"message\":";
    char m[96];
    snprintf(m, sizeof(m), "index %d out of bounds for length %d", idx, length);
    out += fkiab::json_escape_string(m);
    out += ",\"$h\":null}}";
    return out;
}

}  // namespace

// Returns the array length, or -1 when `arr` is null or not an array.
JB_EXPORT jint jb_arrayLength(jobject arr) {
    JNIEnv *env = jenv();
    if (!env || !arr) return -1;
    ArrayClassInfo info = array_class_info(env, arr);
    if (!info.isArray) return -1;
    jsize n = env->GetArrayLength((jarray)arr);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return -1; }
    return n;
}

// Read element `idx` as the result envelope. Primitive components come back as
// JSON numbers/booleans, object components as {"$h"}.
JB_EXPORT char *jb_arrayGetJson(jobject arr, jint idx) {
    JNIEnv *env = jenv();
    if (!env || !arr) return dup_cstr("null");
    ArrayClassInfo info = array_class_info(env, arr);
    if (!info.isArray) return dup_cstr(array_index_error(idx, 0).c_str());
    const jsize n = env->GetArrayLength((jarray)arr);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return dup_cstr("null"); }
    if (idx < 0 || idx >= n) return dup_cstr(array_index_error(idx, (int)n).c_str());

    std::string value = array_element_json(env, arr, idx, info.component);
    if (env->ExceptionCheck()) { env->ExceptionClear(); value = "null"; }
    return dup_cstr(result_or_exception(env, value).c_str());
}

// Write element `idx` from JSON. Returns 1 on success, 0 on failure (bounds,
// parse error, or a component-type mismatch, which is cleared).
JB_EXPORT jint jb_arraySetJson(jobject arr, jint idx, const char *json) {
    JNIEnv *env = jenv();
    if (!env || !arr || idx < 0 || !json) return 0;
    ArrayClassInfo info = array_class_info(env, arr);
    if (!info.isArray) return 0;
    const jsize n = env->GetArrayLength((jarray)arr);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return 0; }
    if (idx >= n) return 0;

    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, json, -1, nullptr)) { g_object_unref(p); return 0; }
    JsonNode *root = json_parser_get_root(p);
    if (!json_node_is_null(root)) {
        jobject created = nullptr;
        set_array_element(env, arr, idx, info.component, root, &created);
        // json_to_boxed minted a tracked global ref only so it could be stored;
        // the array now holds its own reference, so release ours.
        if (created) JB_deleteGlobal(created);
    }
    g_object_unref(p);
    if (env->ExceptionCheck()) {
        // SetObjectArrayElement raises ArrayStoreException on a wrong component
        // type; reporting success here would hide a write that never happened.
        flog("arraySet: exception storing element %d\n", (int)idx);
        env->ExceptionClear();
        return 0;
    }
    return 1;
}

// ---- Non-virtual (superclass) call --------------------------------------
//
// $super needs to invoke the superclass implementation of a method on a given
// instance, which JNI exposes as CallNonvirtual<Type>MethodA with the
// superclass jclass. JB_callNonVirtual exists but takes varargs, so it cannot
// be driven from JSON. This export mirrors jb_callVirtualJson but resolves the
// method on `dotName`'s superclass.
JB_EXPORT char *jb_callSuperJson(jobject obj, const char *dotName,
                                 const char *name, const char *sig,
                                 const char *argsJson) {
    JNIEnv *env = jenv();
    if (!env || !obj || !dotName || !name || !sig) return dup_cstr("null");

    std::vector<char> types;
    char rt = 0;
    if (!sig_arg_types(sig, types, &rt)) {
        flog("callSuperJson: invalid sig %s\n", sig);
        return dup_cstr("null");
    }

    jclass cls = JB_findClass(dotName);
    if (!cls) return dup_cstr("null");

    if (env->PushLocalFrame(64 + (jint)types.size() * 2) != 0) return dup_cstr("null");

    std::string result = "null";
    {
        ParsedArgs parsed;
        if (!parse_args_array(argsJson, types, env, parsed)) {
            env->PopLocalFrame(nullptr);
            return dup_cstr("null");
        }
        std::vector<jobject> locals;
        std::vector<jvalue> jv;
        unbox_jvalues(env, types, parsed, locals, jv);

        jmethodID mid = env->GetMethodID(cls, name, sig);
        if (!mid) env->ExceptionClear();
        if (!mid) {
            // A $super call that resolves to nothing is a script bug, not a
            // legitimate null result: report it instead of returning null.
            std::string out = "{\"ok\":false,\"error\":{\"class\":";
            out += fkiab::json_escape_string("java.lang.NoSuchMethodError");
            out += ",\"message\":";
            std::string msg = std::string(name) + sig + " not found on " + dotName;
            out += fkiab::json_escape_string(msg.c_str());
            out += ",\"$h\":null}}";
            env->PopLocalFrame(nullptr);
            return dup_cstr(out.c_str());
        }
        {
            const jvalue *jvp = jv.empty() ? nullptr : jv.data();
            char num[64];
            switch (rt) {
                case 'V': env->CallNonvirtualVoidMethodA(obj, cls, mid, jvp); result = "null"; break;
                case 'Z': result = env->CallNonvirtualBooleanMethodA(obj, cls, mid, jvp) ? "true" : "false"; break;
                case 'B': snprintf(num, sizeof(num), "%d", (int)env->CallNonvirtualByteMethodA(obj, cls, mid, jvp)); result = num; break;
                case 'C': snprintf(num, sizeof(num), "%d", (int)env->CallNonvirtualCharMethodA(obj, cls, mid, jvp)); result = num; break;
                case 'S': snprintf(num, sizeof(num), "%d", (int)env->CallNonvirtualShortMethodA(obj, cls, mid, jvp)); result = num; break;
                case 'I': snprintf(num, sizeof(num), "%d", (int)env->CallNonvirtualIntMethodA(obj, cls, mid, jvp)); result = num; break;
                case 'J': snprintf(num, sizeof(num), "%lld", (long long)env->CallNonvirtualLongMethodA(obj, cls, mid, jvp)); result = num; break;
                case 'F': result = fkiab::json_number_double((double)env->CallNonvirtualFloatMethodA(obj, cls, mid, jvp)); break;
                case 'D': result = fkiab::json_number_double(env->CallNonvirtualDoubleMethodA(obj, cls, mid, jvp)); break;
                case 'L': case '[': {
                    jobject r = env->CallNonvirtualObjectMethodA(obj, cls, mid, jvp);
                    result = jobj_result(env, r);
                    if (r) env->DeleteLocalRef(r);
                    break;
                }
                default: break;
            }
        }
    }

    env->PopLocalFrame(nullptr);
    return dup_cstr(result_or_exception(env, result).c_str());
}

// Address table for the QJS payload. Zygisk's special loader does not
// register libfkiab.so in the linker's module list, so
// Process.enumerateModules / Module.getGlobalExportByName cannot find
// the jb_* exports. gum_runner prepends this JSON to the script source
// so the payload can bind NativeFunctions without symbol lookup.
JB_EXPORT const char *jb_exportsJson(void) {
    static char buf[2048];
    static bool init = false;
    if (!init) {
        snprintf(buf, sizeof(buf),
            "{\"freeStr\":\"%p\",\"findClass\":\"%p\",\"methodsJson\":\"%p\","
            "\"fieldsJson\":\"%p\",\"hookMethodJs\":\"%p\",\"hookConstructorJs\":\"%p\","
            "\"unhook\":\"%p\",\"argsToJson\":\"%p\",\"setArgJson\":\"%p\","
            "\"callOriginalJson\":\"%p\",\"boxJson\":\"%p\","
            "\"callStaticJson\":\"%p\",\"callVirtualJson\":\"%p\","
            "\"newObjectJson\":\"%p\",\"getFieldJson\":\"%p\",\"setFieldJson\":\"%p\","
            "\"getStaticFieldJson\":\"%p\",\"setStaticFieldJson\":\"%p\","
            "\"newArrayJson\":\"%p\","
            "\"release\":\"%p\",\"sigOf\":\"%p\","
            "\"isSameObject\":\"%p\",\"newGlobalRef\":\"%p\",\"superclassName\":\"%p\","
            "\"arrayLength\":\"%p\",\"arrayGetJson\":\"%p\",\"arraySetJson\":\"%p\","
            "\"callSuperJson\":\"%p\"}",
            (void *)jb_freeStr, (void *)jb_findClass, (void *)jb_methodsJson,
            (void *)jb_fieldsJson, (void *)jb_hookMethodJs, (void *)jb_hookConstructorJs,
            (void *)jb_unhook, (void *)jb_argsToJson, (void *)jb_setArgJson,
            (void *)jb_callOriginalJson, (void *)jb_boxJson,
            (void *)jb_callStaticJson, (void *)jb_callVirtualJson,
            (void *)jb_newObjectJson, (void *)jb_getFieldJson, (void *)jb_setFieldJson,
            (void *)jb_getStaticFieldJson, (void *)jb_setStaticFieldJson,
            (void *)jb_newArrayJson,
            (void *)jb_release, (void *)jb_sigOf,
            (void *)jb_isSameObject, (void *)jb_newGlobalRef,
            (void *)jb_superclassName,
            (void *)jb_arrayLength, (void *)jb_arrayGetJson, (void *)jb_arraySetJson,
            (void *)jb_callSuperJson);
        init = true;
    }
    return buf;
}
