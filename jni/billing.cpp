// Thin native entry for the Java billing port.
// All discovery and hooking lives in helper/src/qzx/hlp/*.java; this file only
// collects the app's apk paths and hands off to qzx.hlp.IabModule via
// qzx.hlp.Hooker (the one helper class the bridge already holds a ref for).

#include "billing.h"

#include <jni.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "config.h"
#include "java_bridge.h"
#include "log.h"
#include "project_paths.h"
#include "util.h"

static constexpr const char *kStartSig =
    "([Ljava/lang/String;Ljava/lang/ClassLoader;Landroid/app/Application;)V";

static std::string current_package() {
    std::string pkg;
    FILE *f = fopen("/proc/self/cmdline", "rb");
    if (f) {
        char buf[512] = {0};
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        pkg.assign(buf, strnlen(buf, n));
        // cmdline is "pkg" or "pkg:sub" — apk paths contain only "pkg".
        auto colon = pkg.find(':');
        if (colon != std::string::npos) pkg.erase(colon);
    }
    return pkg;
}

// ---- apk paths of this app from /proc/self/maps ----
static std::vector<std::string> collect_apk_paths(const std::string &pkg) {
    std::set<std::string> out;
    FILE *f = fopen("/proc/self/maps", "rb");
    if (!f) return {};
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char *p = strchr(line, '/');
        if (!p) continue;
        char *nl = strpbrk(p, "\r\n");
        if (nl) *nl = 0;
        std::string path(p);
        if (path.size() < 4 || path.compare(path.size() - 4, 4, ".apk") != 0)
            continue;
        if (!pkg.empty() && path.find(pkg) == std::string::npos) continue;
        out.insert(path);
    }
    fclose(f);
    return std::vector<std::string>(out.begin(), out.end());
}

bool billing_init(JNIEnv *env) {
    if (!env) return false;

    std::string pkg = current_package();
    auto cfg = load_config(project_paths().base, pkg);
    if (!cfg.has_value() || !cfg->billing_enabled) {
        flog("billing: disabled by config for %s\n", pkg.c_str());
        return true;
    }

    auto apks = collect_apk_paths(pkg);
    if (apks.empty()) {
        flog("billing: no apk paths in /proc/self/maps\n");
        return false;
    }
    for (const auto &p : apks) flog("billing: apk %s\n", p.c_str());

    jclass hooker = JB_hookerClass();
    jobject appCl = JB_appClassLoader();
    if (!hooker || !appCl) {
        flog("billing: helper class / app ClassLoader unavailable\n");
        return false;
    }

    jclass strCls = env->FindClass("java/lang/String");
    jclass clCls = env->FindClass("java/lang/ClassLoader");
    jclass atCls = env->FindClass("android/app/ActivityThread");
    if (!strCls || !clCls || !atCls) {
        env->ExceptionClear();
        flog("billing: core framework classes missing\n");
        return false;
    }

    // The reference port captured the Application from its onCreate hook; the
    // bridge already waited for this one during JB_init, so hand it over.
    jobject app = nullptr;
    jmethodID curApp = env->GetStaticMethodID(atCls, "currentApplication",
                                               "()Landroid/app/Application;");
    if (curApp) {
        app = env->CallStaticObjectMethod(atCls, curApp);
        if (env->ExceptionCheck() || !app) {
            env->ExceptionClear();
            app = nullptr;
        }
    } else {
        env->ExceptionClear();
    }

    jobjectArray arr = env->NewObjectArray((jsize)apks.size(), strCls, nullptr);
    for (size_t i = 0; i < apks.size(); i++) {
        jstring s = env->NewStringUTF(apks[i].c_str());
        env->SetObjectArrayElement(arr, (jsize)i, s);
        env->DeleteLocalRef(s);
    }

    jmethodID start =
        env->GetStaticMethodID(hooker, "startBilling", kStartSig);
    if (!start) {
        env->ExceptionClear();
        flog("billing: qzx.hlp.Hooker.startBilling not found\n");
        return false;
    }

    flog("billing: handing off to qzx.hlp.IabModule (%zu apks, app=%p)\n",
         apks.size(), (void *)app);
    env->CallStaticVoidMethod(hooker, start, arr, appCl, app);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        flog("billing: IabModule.start threw\n");
        return false;
    }

    flog("billing: IabModule.start returned\n");
    return true;
}
