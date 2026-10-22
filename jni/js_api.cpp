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

#include "frida-gumjs.h"

#include "java_bridge.h"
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

// Parse a JSON array into a C++ vector of per-position type chars (from sig),
// returning boxed global jobjects (caller frees via release).
// sig is full "(...)X"; we skip '(' and parse arg types.
static std::vector<char> sig_arg_types(const char *sig) {
    std::vector<char> out;
    if (!sig || sig[0] != '(') return out;
    const char *p = sig + 1;
    while (*p && *p != ')') {
        if (*p == 'L') {
            out.push_back('L');
            while (*p && *p != ';') p++;
            if (*p == ';') p++;
        } else if (*p == '[') {
            out.push_back('[');
            p++;
            if (*p == 'L') { while (*p && *p != ';') p++; if (*p==';') p++; }
            else p++;
        } else {
            out.push_back(*p);
            p++;
        }
    }
    return out;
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
                        if (jpn) env->ReleaseStringUTFChars(jpn, cn2);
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
                    if (jrn) env->ReleaseStringUTFChars(jrn, rn);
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

                if (jmn) env->ReleaseStringUTFChars(jmn, mn);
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

// ---- fieldsJson(dotName) â†’ JSON array of {name, sig, static} ----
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

        if (jfn) env->ReleaseStringUTFChars(jfn, fn);
        if (jtn) env->ReleaseStringUTFChars(jtn, tn);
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
    JNIEnv *env = jenv();
    if (!env || !args) return dup_cstr("[]");

    JsonBuilder *b = json_builder_new();
    json_builder_begin_array(b);
    jsize n = env->GetArrayLength(args);
    for (jsize i = 0; i < n; i++) {
        jobject a = env->GetObjectArrayElement(args, i);
        if (!a) {
            json_builder_add_null_value(b);
            continue;
        }
        // Runtime type inspection: if it's a String â†’ string; if boxed
        // primitive â†’ unbox generically; else handle.
        jclass c = env->GetObjectClass(a);
        jclass strCls = env->FindClass("java/lang/String");
        jclass intCls = env->FindClass("java/lang/Integer");
        jclass longCls = env->FindClass("java/lang/Long");
        jclass boolCls = env->FindClass("java/lang/Boolean");
        jclass doubleCls = env->FindClass("java/lang/Double");
        jclass floatCls = env->FindClass("java/lang/Float");
        if (env->IsInstanceOf(a, strCls)) {
            obj_to_json(b, a, 'L', env);
        } else if (env->IsInstanceOf(a, intCls)) {
            obj_to_json(b, a, 'I', env);
        } else if (env->IsInstanceOf(a, longCls)) {
            obj_to_json(b, a, 'J', env);
        } else if (env->IsInstanceOf(a, boolCls)) {
            obj_to_json(b, a, 'Z', env);
        } else if (env->IsInstanceOf(a, doubleCls)) {
            obj_to_json(b, a, 'D', env);
        } else if (env->IsInstanceOf(a, floatCls)) {
            obj_to_json(b, a, 'F', env);
        } else {
            obj_to_json(b, a, 'L', env);  // handle
        }
        env->DeleteLocalRef(strCls);
        env->DeleteLocalRef(intCls);
        env->DeleteLocalRef(longCls);
        env->DeleteLocalRef(boolCls);
        env->DeleteLocalRef(doubleCls);
        env->DeleteLocalRef(floatCls);
        env->DeleteLocalRef(c);
        env->DeleteLocalRef(a);
    }
    json_builder_end_array(b);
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

// ---- callOriginalJson(hookId, args) â†’ JSON result ----
// Primitives as numbers/bools, Strings as JSON strings, other objects as
// {"$h"} (fresh owned global). Null for void / errors.
// No JsonBuilder: json_to_string on a scalar root node faults in this glib
// build (same crash as jb_callStaticJson, fixed there with snprintf).
JB_EXPORT char *jb_callOriginalJson(int hookId, jobjectArray args) {
    JNIEnv *env = jenv();
    if (!env) return dup_cstr("null");
    char rt = JB_retTypeOf(hookId);
    jvalue r = JB_callOriginal(hookId, args);
    if (env->ExceptionCheck()) env->ExceptionClear();

    char result[512] = "null";
    switch (rt) {
        case 'V': strcpy(result, "null"); break;
        case 'Z': snprintf(result, sizeof(result), "%s", r.z ? "true" : "false"); break;
        case 'B': snprintf(result, sizeof(result), "%d", (int)r.b); break;
        case 'C': snprintf(result, sizeof(result), "%d", (int)r.c); break;
        case 'S': snprintf(result, sizeof(result), "%d", (int)r.s); break;
        case 'I': snprintf(result, sizeof(result), "%d", (int)r.i); break;
        case 'J': snprintf(result, sizeof(result), "%lld", (long long)r.j); break;
        case 'F': snprintf(result, sizeof(result), "%g", (double)r.f); break;
        case 'D': snprintf(result, sizeof(result), "%g", r.d); break;
        case 'L': case '[': {
            if (r.l) {
                jclass strCls = env->FindClass("java/lang/String");
                if (strCls && env->IsInstanceOf(r.l, strCls)) {
                    const char *s = env->GetStringUTFChars((jstring)r.l, nullptr);
                    char esc[512];
                    size_t ei = 0;
                    esc[ei++] = '"';
                    for (const char *q = s ? s : ""; *q && ei < sizeof(esc) - 3; q++) {
                        if (*q == '"' || *q == '\\') esc[ei++] = '\\';
                        esc[ei++] = *q;
                    }
                    esc[ei++] = '"';
                    esc[ei] = 0;
                    if (s) env->ReleaseStringUTFChars((jstring)r.l, s);
                    snprintf(result, sizeof(result), "%s", esc);
                } else {
                    jobject g = JB_newGlobal(r.l);
                    snprintf(result, sizeof(result), "{\"$h\":\"0x%p\"}", (void *)g);
                }
                if (strCls) env->DeleteLocalRef(strCls);
                env->DeleteLocalRef(r.l);
            }
            break;
        }
        default: strcpy(result, "null"); break;
    }
    flog("callOriginalJson: hookId=%d rt=%c returning %s\n", hookId, rt, result);
    return dup_cstr(result);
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
                case 'J': { jlong v = (jlong)json_node_get_double(el);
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
// Each returns a JSON string: primitives as numbers, objects as {"$h"}.

static jobject *parse_args_array(const char *argsJson, const std::vector<char> &types,
                                 JNIEnv *env, int *count, bool **createdOut) {
    *count = 0;
    *createdOut = nullptr;
    if (!argsJson) return nullptr;
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, argsJson, -1, nullptr)) {
        g_object_unref(p);
        return nullptr;
    }
    JsonNode *root = json_parser_get_root(p);
    if (json_node_get_node_type(root) != JSON_NODE_ARRAY) {
        g_object_unref(p);
        return nullptr;
    }
    JsonArray *arr = json_node_get_array(root);
    jsize n = (jsize)json_array_get_length(arr);
    if (n != (jsize)types.size()) {
        g_object_unref(p);
        return nullptr;
    }
    jobject *out = new jobject[n];
    bool *created = new bool[n];
    for (jsize i = 0; i < n; i++) {
        JsonNode *el = json_array_get_element(arr, (guint)i);
        out[i] = json_to_boxed(el, types[i], env, &created[i]);
    }
    *count = n;
    *createdOut = created;
    g_object_unref(p);
    return out;
}

// Frees only the elements we created; {"$h"} handles belong to the JS glue.
static void free_args_array(jobject *args, bool *created, int n) {
    if (created) {
        for (int i = 0; i < n; i++)
            if (args[i] && created[i]) JB_deleteGlobal(args[i]);
        delete[] created;
    }
    delete[] args;
}

// Serialize a returned jobject into a JSON result buffer: String â†’ escaped
// JSON string, other objects â†’ {"$h"} tracked global, null/exception â†’ null.
// NOTE: no JsonBuilder here â€” scalar/no-begin roots fault at 0x0 in
// json_to_string on this glib build (array roots are fine).
static void jobj_result(JNIEnv *env, jobject r, char *result, size_t sz) {
    if (env->ExceptionCheck()) {
        jobject exc = env->ExceptionOccurred();
        env->ExceptionClear();
        char en[128] = "?";
        if (exc) {
            jclass ec = env->GetObjectClass(exc);
            jmethodID gn = ec ? env->GetMethodID(ec, "getName", "()Ljava/lang/String;") : nullptr;
            if (gn) {
                jstring jn = (jstring)env->CallObjectMethod(exc, gn);
                if (!env->ExceptionCheck() && jn) {
                    const char *s = env->GetStringUTFChars(jn, nullptr);
                    snprintf(en, sizeof(en), "%s", s ? s : "?");
                    if (s) env->ReleaseStringUTFChars(jn, s);
                }
                env->ExceptionClear();
            }
            if (ec) env->DeleteLocalRef(ec);
            env->DeleteLocalRef(exc);
        }
        flog("jobj_result: EXCEPTION %s\n", en);
        snprintf(result, sz, "null");
        return;
    }
    if (!r) { snprintf(result, sz, "null"); return; }
    jclass strCls = env->FindClass("java/lang/String");
    if (strCls && env->IsInstanceOf(r, strCls)) {
        const char *s = env->GetStringUTFChars((jstring)r, nullptr);
        char esc[400];
        size_t ei = 0;
        esc[ei++] = '"';
        for (const char *q = s ? s : ""; *q && ei < sizeof(esc) - 3; q++) {
            if (*q == '"' || *q == '\\') esc[ei++] = '\\';
            esc[ei++] = *q;
        }
        esc[ei++] = '"';
        esc[ei] = 0;
        if (s) env->ReleaseStringUTFChars((jstring)r, s);
        snprintf(result, sz, "%s", esc);
    } else {
        jobject g = JB_newGlobal(r);
        if (g) snprintf(result, sz, "{\"$h\":\"0x%p\"}", (void *)g);
        else snprintf(result, sz, "null");
    }
    if (strCls) env->DeleteLocalRef(strCls);
}

JB_EXPORT char *jb_callStaticJson(jclass cls, const char *name, const char *sig,
                                  const char *argsJson) {
    flog("callStaticJson: cls=%p name=%s sig=%s args=%s\n",
         (void *)cls, name ? name : "(null)", sig ? sig : "(null)",
         argsJson ? argsJson : "(null)");
    JNIEnv *env = jenv();
    if (!env || !cls || !sig) return dup_cstr("null");
    if (env->PushLocalFrame(64) != 0) return dup_cstr("null");

    std::vector<char> types = sig_arg_types(sig);
    int n = 0;
    bool *boxedCreated = nullptr;
    jobject *boxed = parse_args_array(argsJson, types, env, &n, &boxedCreated);
    flog("callStaticJson: parsed n=%d boxed=%p\n", n, (void *)boxed);
    if (!boxed && n > 0) {
        flog("callStaticJson: parse_args_array failed\n");
        env->PopLocalFrame(nullptr);
        return dup_cstr("null");
    }

    char rt = 0;
    {
        const char *rp = strrchr(sig, ')');
        rt = rp ? rp[1] : sig[strlen(sig) - 1];
    }
    jvalue *jv = new jvalue[n > 0 ? n : 1];
    jobject *locals = new jobject[n > 0 ? n : 1];
    for (int i = 0; i < n; i++) {
        locals[i] = boxed[i] ? env->NewLocalRef(boxed[i]) : nullptr;
        if (types[i] == 'L' || types[i] == '[') {
            jv[i].l = locals[i];
        } else if (types[i] == 'Z') {
            jv[i].z = locals[i] ? env->CallBooleanMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "booleanValue", "()Z")) : JNI_FALSE;
        } else if (types[i] == 'I') {
            jv[i].i = locals[i] ? env->CallIntMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "intValue", "()I")) : 0;
        } else if (types[i] == 'J') {
            jv[i].j = locals[i] ? env->CallLongMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "longValue", "()J")) : 0;
        } else if (types[i] == 'D') {
            jv[i].d = locals[i] ? env->CallDoubleMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "doubleValue", "()D")) : 0.0;
        } else if (types[i] == 'F') {
            jv[i].f = locals[i] ? env->CallFloatMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "floatValue", "()F")) : 0.0f;
        } else if (types[i] == 'S') {
            jv[i].s = locals[i] ? env->CallShortMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "shortValue", "()S")) : 0;
        } else if (types[i] == 'B') {
            jv[i].b = locals[i] ? env->CallByteMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "byteValue", "()B")) : 0;
        } else if (types[i] == 'C') {
            jv[i].c = locals[i] ? env->CallCharMethod(locals[i],
                env->GetMethodID(env->GetObjectClass(locals[i]), "charValue", "()C")) : 0;
        }
    }

    jmethodID mid = env->GetStaticMethodID(cls, name, sig);
    flog("callStaticJson: mid=%p\n", (void *)mid);
    if (!mid) { env->ExceptionClear(); }

    char result[32] = "null";
    if (mid) {
        switch (rt) {
            case 'V':
                env->CallStaticVoidMethodA(cls, mid, jv);
                strcpy(result, "null");
                break;
            case 'Z': snprintf(result, sizeof(result), "%s",
                env->CallStaticBooleanMethodA(cls, mid, jv) ? "true" : "false"); break;
            case 'I': {
                jint rv = env->CallStaticIntMethodA(cls, mid, jv);
                flog("callStaticJson: CallStaticIntMethodA returned %d\n", (int)rv);
                snprintf(result, sizeof(result), "%d", (int)rv);
                break;
            }
            case 'J': snprintf(result, sizeof(result), "%lld",
                (long long)env->CallStaticLongMethodA(cls, mid, jv)); break;
            case 'D': snprintf(result, sizeof(result), "%g",
                env->CallStaticDoubleMethodA(cls, mid, jv)); break;
            case 'F': snprintf(result, sizeof(result), "%g",
                (double)env->CallStaticFloatMethodA(cls, mid, jv)); break;
            case 'S': snprintf(result, sizeof(result), "%d",
                (int)env->CallStaticShortMethodA(cls, mid, jv)); break;
            case 'B': snprintf(result, sizeof(result), "%d",
                (int)env->CallStaticByteMethodA(cls, mid, jv)); break;
            case 'C': snprintf(result, sizeof(result), "%d",
                (int)env->CallStaticCharMethodA(cls, mid, jv)); break;
            case 'L': case '[': {
                jobject r = env->CallStaticObjectMethodA(cls, mid, jv);
                if (env->ExceptionCheck()) {
                    jobject exc = env->ExceptionOccurred();
                    env->ExceptionClear();
                    char en[128] = "?";
                    if (exc) {
                        jclass ec = env->GetObjectClass(exc);
                        jmethodID gn = ec ? env->GetMethodID(ec, "getName", "()Ljava/lang/String;") : nullptr;
                        if (gn) {
                            jstring jn = (jstring)env->CallObjectMethod(exc, gn);
                            if (!env->ExceptionCheck() && jn) {
                                const char *s = env->GetStringUTFChars(jn, nullptr);
                                snprintf(en, sizeof(en), "%s", s ? s : "?");
                                if (s) env->ReleaseStringUTFChars(jn, s);
                            }
                            env->ExceptionClear();
                        }
                        if (ec) env->DeleteLocalRef(ec);
                        env->DeleteLocalRef(exc);
                    }
                    flog("callStaticJson: EXCEPTION %s\n", en);
                    strcpy(result, "null");
                }
                else if (!r) { flog("callStaticJson: null result\n"); strcpy(result, "null"); }
                else {
                    jclass strCls = env->FindClass("java/lang/String");
                    if (env->IsInstanceOf(r, strCls)) {
                        const char *s = env->GetStringUTFChars((jstring)r, nullptr);
                        char esc[512];
                        size_t ei = 0;
                        esc[ei++] = '"';
                        for (const char *q = s ? s : ""; *q && ei < sizeof(esc) - 3; q++) {
                            if (*q == '"' || *q == '\\') esc[ei++] = '\\';
                            esc[ei++] = *q;
                        }
                        esc[ei++] = '"';
                        esc[ei] = 0;
                        if (s) env->ReleaseStringUTFChars((jstring)r, s);
                        snprintf(result, sizeof(result), "%s", esc);
                    } else {
                        jobject g = JB_newGlobal(r);
                        snprintf(result, sizeof(result), "{\"$h\":\"0x%p\"}", (void *)g);
                    }
                    if (strCls) env->DeleteLocalRef(strCls);
                    env->DeleteLocalRef(r);
                }
                break;
            }
            default: strcpy(result, "null"); break;
        }
        if (env->ExceptionCheck()) { env->ExceptionClear(); }
    }

    delete[] locals;
    delete[] jv;
    // Leak boxed globals on purpose â€” JB_newGlobal tracked refs are released
    // by JS glue via jb_release; for freshly-created strings from args we
    // just drop them (small one-shot leak per call, acceptable for now).
    // free_args_array(boxed, boxedCreated, n);  // was crashing in cleanup
    (void)boxedCreated;

    char out[600];
    snprintf(out, sizeof(out), "%s", result);
    env->PopLocalFrame(nullptr);
    flog("callStaticJson: returning %s\n", out);
    return dup_cstr(out);
}

JB_EXPORT char *jb_callVirtualJson(jobject obj, const char *name, const char *sig,
                                   const char *argsJson) {
    // Same dispatch pattern as callStatic but instance methods.
    JNIEnv *env = jenv();
    if (!env || !obj || !sig) return dup_cstr("null");
    std::vector<char> types = sig_arg_types(sig);
    int n = 0;
    bool *boxedCreated = nullptr;
    jobject *boxed = parse_args_array(argsJson, types, env, &n, &boxedCreated);

    jclass cls = env->GetObjectClass(obj);
    jobject *locals = new jobject[n];
    for (int i = 0; i < n; i++) locals[i] = boxed[i] ? env->NewLocalRef(boxed[i]) : nullptr;

    jvalue *jv = new jvalue[n];
    for (int i = 0; i < n; i++) {
        if (types[i] == 'L' || types[i] == '[') jv[i].l = locals[i];
        else if (types[i] == 'Z') jv[i].z = locals[i] ? env->CallBooleanMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "booleanValue", "()Z")) : JNI_FALSE;
        else if (types[i] == 'I') jv[i].i = locals[i] ? env->CallIntMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "intValue", "()I")) : 0;
        else if (types[i] == 'J') jv[i].j = locals[i] ? env->CallLongMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "longValue", "()J")) : 0;
        else if (types[i] == 'D') jv[i].d = locals[i] ? env->CallDoubleMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "doubleValue", "()D")) : 0.0;
        else if (types[i] == 'F') jv[i].f = locals[i] ? env->CallFloatMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "floatValue", "()F")) : 0.0f;
        else if (types[i] == 'S') jv[i].s = locals[i] ? env->CallShortMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "shortValue", "()S")) : 0;
        else if (types[i] == 'B') jv[i].b = locals[i] ? env->CallByteMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "byteValue", "()B")) : 0;
        else if (types[i] == 'C') jv[i].c = locals[i] ? env->CallCharMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "charValue", "()C")) : 0;
    }

    char rt = 0;
    {
        const char *rp = strrchr(sig, ')');
        rt = rp ? rp[1] : sig[strlen(sig) - 1];
    }
    jmethodID mid = env->GetMethodID(cls, name, sig);
    if (!mid) env->ExceptionClear();

    char result[512] = "null";
    if (mid) {
        switch (rt) {
            case 'V': env->CallVoidMethodA(obj, mid, jv); strcpy(result, "null"); break;
            case 'Z': snprintf(result, sizeof(result), "%s",
                env->CallBooleanMethodA(obj, mid, jv) ? "true" : "false"); break;
            case 'I': snprintf(result, sizeof(result), "%d", (int)env->CallIntMethodA(obj, mid, jv)); break;
            case 'J': snprintf(result, sizeof(result), "%lld", (long long)env->CallLongMethodA(obj, mid, jv)); break;
            case 'D': snprintf(result, sizeof(result), "%g", env->CallDoubleMethodA(obj, mid, jv)); break;
            case 'F': snprintf(result, sizeof(result), "%g", (double)env->CallFloatMethodA(obj, mid, jv)); break;
            case 'S': snprintf(result, sizeof(result), "%d", (int)env->CallShortMethodA(obj, mid, jv)); break;
            case 'B': snprintf(result, sizeof(result), "%d", (int)env->CallByteMethodA(obj, mid, jv)); break;
            case 'C': snprintf(result, sizeof(result), "%d", (int)env->CallCharMethodA(obj, mid, jv)); break;
            case 'L': case '[': {
                jobject r = env->CallObjectMethodA(obj, mid, jv);
                jobj_result(env, r, result, sizeof(result));
                if (r) env->DeleteLocalRef(r);
                break;
            }
            default: break;
        }
        if (env->ExceptionCheck()) { env->ExceptionClear(); snprintf(result, sizeof(result), "null"); }
    }
    for (int i = 0; i < n; i++) if (locals[i]) env->DeleteLocalRef(locals[i]);
    delete[] locals;
    delete[] jv;
    if (boxed) free_args_array(boxed, boxedCreated, n);
    env->DeleteLocalRef(cls);

    return dup_cstr(result);
}

JB_EXPORT char *jb_newObjectJson(jclass cls, const char *sig, const char *argsJson) {
    JNIEnv *env = jenv();
    if (!env || !cls || !sig) return dup_cstr("null");
    std::vector<char> types = sig_arg_types(sig);
    int n = 0;
    bool *boxedCreated = nullptr;
    jobject *boxed = parse_args_array(argsJson, types, env, &n, &boxedCreated);

    jobject *locals = new jobject[n];
    for (int i = 0; i < n; i++) locals[i] = boxed[i] ? env->NewLocalRef(boxed[i]) : nullptr;
    jvalue *jv = new jvalue[n];
    for (int i = 0; i < n; i++) {
        if (types[i] == 'L' || types[i] == '[') jv[i].l = locals[i];
        else if (types[i] == 'Z') jv[i].z = locals[i] ? env->CallBooleanMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "booleanValue", "()Z")) : JNI_FALSE;
        else if (types[i] == 'I') jv[i].i = locals[i] ? env->CallIntMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "intValue", "()I")) : 0;
        else if (types[i] == 'J') jv[i].j = locals[i] ? env->CallLongMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "longValue", "()J")) : 0;
        else if (types[i] == 'D') jv[i].d = locals[i] ? env->CallDoubleMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "doubleValue", "()D")) : 0.0;
        else if (types[i] == 'F') jv[i].f = locals[i] ? env->CallFloatMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "floatValue", "()F")) : 0.0f;
        else if (types[i] == 'S') jv[i].s = locals[i] ? env->CallShortMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "shortValue", "()S")) : 0;
        else if (types[i] == 'B') jv[i].b = locals[i] ? env->CallByteMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "byteValue", "()B")) : 0;
        else if (types[i] == 'C') jv[i].c = locals[i] ? env->CallCharMethod(locals[i], env->GetMethodID(env->GetObjectClass(locals[i]), "charValue", "()C")) : 0;
    }

    jmethodID ctor = env->GetMethodID(cls, "<init>", sig);
    if (!ctor) env->ExceptionClear();

    char result[512] = "null";
    if (ctor) {
        jobject obj = env->NewObjectA(cls, ctor, jv);
        if (env->ExceptionCheck() || !obj) {
            env->ExceptionClear();
            strcpy(result, "null");
        } else {
            jobject g = JB_newGlobal(obj);
            if (g) snprintf(result, sizeof(result), "{\"$h\":\"0x%p\"}", (void *)g);
            env->DeleteLocalRef(obj);
        }
    }
    for (int i = 0; i < n; i++) if (locals[i]) env->DeleteLocalRef(locals[i]);
    delete[] locals;
    delete[] jv;
    if (boxed) free_args_array(boxed, boxedCreated, n);

    return dup_cstr(result);
}

// ---- Field JSON access ----
JB_EXPORT char *jb_getFieldJson(jobject obj, const char *name, const char *sig) {
    JNIEnv *env = jenv();
    if (!env || !obj || !sig) return dup_cstr("null");
    jclass cls = env->GetObjectClass(obj);
    jfieldID fid = env->GetFieldID(cls, name, sig);
    if (!fid) { env->ExceptionClear(); env->DeleteLocalRef(cls); return dup_cstr("null"); }
    char result[512] = "null";
    char t = sig[0];
    switch (t) {
        case 'Z': snprintf(result, sizeof(result), "%s", env->GetBooleanField(obj, fid) ? "true" : "false"); break;
        case 'I': snprintf(result, sizeof(result), "%d", (int)env->GetIntField(obj, fid)); break;
        case 'J': snprintf(result, sizeof(result), "%lld", (long long)env->GetLongField(obj, fid)); break;
        case 'D': snprintf(result, sizeof(result), "%g", env->GetDoubleField(obj, fid)); break;
        case 'F': snprintf(result, sizeof(result), "%g", (double)env->GetFloatField(obj, fid)); break;
        case 'S': snprintf(result, sizeof(result), "%d", (int)env->GetShortField(obj, fid)); break;
        case 'B': snprintf(result, sizeof(result), "%d", (int)env->GetByteField(obj, fid)); break;
        case 'C': snprintf(result, sizeof(result), "%d", (int)env->GetCharField(obj, fid)); break;
        default: {
            jobject r = env->GetObjectField(obj, fid);
            jobj_result(env, r, result, sizeof(result));
            if (r) env->DeleteLocalRef(r);
            break;
        }
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); snprintf(result, sizeof(result), "null"); }
    env->DeleteLocalRef(cls);
    return dup_cstr(result);
}

JB_EXPORT bool jb_setFieldJson(jobject obj, const char *name, const char *sig,
                               const char *json) {
    JNIEnv *env = jenv();
    if (!env || !obj || !sig || !json) return false;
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
    env->DeleteLocalRef(cls);
    return true;
}

JB_EXPORT char *jb_getStaticFieldJson(jclass cls, const char *name, const char *sig) {
    JNIEnv *env = jenv();
    if (!env || !cls || !sig) return dup_cstr("null");
    jfieldID fid = env->GetStaticFieldID(cls, name, sig);
    if (!fid) { env->ExceptionClear(); return dup_cstr("null"); }
    char result[512] = "null";
    char t = sig[0];
    switch (t) {
        case 'Z': snprintf(result, sizeof(result), "%s", env->GetStaticBooleanField(cls, fid) ? "true" : "false"); break;
        case 'I': snprintf(result, sizeof(result), "%d", (int)env->GetStaticIntField(cls, fid)); break;
        case 'J': snprintf(result, sizeof(result), "%lld", (long long)env->GetStaticLongField(cls, fid)); break;
        case 'D': snprintf(result, sizeof(result), "%g", env->GetStaticDoubleField(cls, fid)); break;
        case 'F': snprintf(result, sizeof(result), "%g", (double)env->GetStaticFloatField(cls, fid)); break;
        case 'S': snprintf(result, sizeof(result), "%d", (int)env->GetStaticShortField(cls, fid)); break;
        case 'B': snprintf(result, sizeof(result), "%d", (int)env->GetStaticByteField(cls, fid)); break;
        case 'C': snprintf(result, sizeof(result), "%d", (int)env->GetStaticCharField(cls, fid)); break;
        default: {
            jobject r = env->GetStaticObjectField(cls, fid);
            jobj_result(env, r, result, sizeof(result));
            if (r) env->DeleteLocalRef(r);
            break;
        }
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); snprintf(result, sizeof(result), "null"); }
    return dup_cstr(result);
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
    return true;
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
            "\"release\":\"%p\",\"sigOf\":\"%p\"}",
            (void *)jb_freeStr, (void *)jb_findClass, (void *)jb_methodsJson,
            (void *)jb_fieldsJson, (void *)jb_hookMethodJs, (void *)jb_hookConstructorJs,
            (void *)jb_unhook, (void *)jb_argsToJson, (void *)jb_setArgJson,
            (void *)jb_callOriginalJson, (void *)jb_boxJson,
            (void *)jb_callStaticJson, (void *)jb_callVirtualJson,
            (void *)jb_newObjectJson, (void *)jb_getFieldJson, (void *)jb_setFieldJson,
            (void *)jb_getStaticFieldJson, (void *)jb_setStaticFieldJson,
            (void *)jb_newArrayJson,
            (void *)jb_release, (void *)jb_sigOf);
        init = true;
    }
    return buf;
}
