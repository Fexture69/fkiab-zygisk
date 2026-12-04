#include <jni.h>
#include <unistd.h>

#include <string>

#include "config.h"
#include "inject.h"
#include "java_bridge.h"
#include "log.h"
#include "lsplant_init.h"
#include "maps_hide.h"
#include "project_paths.h"
#include "sysapp.h"
#include "util.h"
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

class GumModule : public zygisk::ModuleBase {
 public:
    void onLoad(Api *api, JNIEnv *env) override {
        this->api = api;
        this->env = env;
        LOGI("onload pid=%d", getpid());
    }

    void preAppSpecialize(AppSpecializeArgs *args) override {
        // A5: user-apps-only gate, decided here while we still have zygote
        // creds. NOTE: this process canNOT read the device_base dir here
        // (SELinux: zygote -> shell_data_file:dir search denied -- proven by
        // avc logs), so the runtime allowlist check runs in
        // postAppSpecialize (app domain CAN read it for untrusted apps).
        // /data/system/packages.xml IS readable here (system_data_file).
        if (!args || !args->nice_name || !this->env) return;
        const char *raw = env->GetStringUTFChars(args->nice_name, nullptr);
        if (!raw) return;
        std::string pkg(raw);
        env->ReleaseStringUTFChars(args->nice_name, raw);
        auto colon = pkg.find(':');
        if (colon != std::string::npos) pkg.erase(colon);

        // system uid (<10000) or isolated app (99000-99999) can never be a
        // targeted user app -- block without touching any file.
        int app_id = (int)args->uid % 100000;
        if (app_id < 10000 || (app_id >= 99000 && app_id <= 99999)) {
            block_system_ = true;
            LOGI("user-apps-only: '%s' has uid %d (system/isolated) -- blocked",
                 pkg.c_str(), (int)args->uid);
            return;
        }

        block_system_ = is_system_package(pkg);
    }

    void postAppSpecialize(const AppSpecializeArgs *args) override {
        if (!args || !args->nice_name || !this->env) {
            if (this->api) {
                this->api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
            }
            return;
        }

        const char *raw_app_name = env->GetStringUTFChars(args->nice_name, nullptr);
        if (!raw_app_name) {
            if (this->api) {
                this->api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
            }
            return;
        }

        std::string app_name = std::string(raw_app_name);
        this->env->ReleaseStringUTFChars(args->nice_name, raw_app_name);

        // Apps may run in a colon-suffixed process (e.g. "pkg:worker").
        // Config matching, the per-app debug log path and code_cache staging all
        // use the base package name.
        auto colon = app_name.find(':');
        if (colon != std::string::npos) app_name.erase(colon);

        LOGI("postAppSpecialize '%s' pid=%d", app_name.c_str(), getpid());

        // A5: user-apps-only. preAppSpecialize already decided with zygote
        // creds (packages.xml ABX codePath probe) -- system/special targets
        // get NO activation at all.
        if (block_system_) {
            LOGI("user-apps-only: skipping system/special app '%s' -- no activation",
                 app_name.c_str());
            this->api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
            return;
        }

        // Allowlist gate: if the package is not listed in the runtime
        // allowlist file, do NOTHING (no maps hide, no LSPlant init, no
        // injection, no gum/QJS) and unload the module. global.js is NOT
        // an activation gate -- a missing script only skips the JS part.
        if (!gum_should_activate(app_name)) {
            this->api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
            return;
        }

        // Hide our module from /proc/self/maps and dl_iterate_phdr.
        hide_module("libfkiab.so");

        // Hook runtime (LSPlant) init — every user app that passed the
        // system-app and allowlist gates. Initializing it for system
        // processes (especially system_server) corrupts ART and bootloops
        // the device, which is what block_system_ prevents above.
        //
        // Lite init: lsplant.cc InitNative is patched to skip
        // ClassLinker/Class/Thread/JitCodeCache hooks -- those either fail on
        // Android 15+ (JitCodeCache GarbageCollectCache removed) or install
        // native trampolines that runtime-integrity scanners flag. Only
        // ArtMethod offsets + the entry-point-swap trampoline are
        // initialized, which is all lsplant::Hook needs.
        auto cfg = load_config(project_paths().base, app_name);
        if (cfg.has_value() && cfg->enabled) {
            LOGI("target package: hook runtime init (lite)");
            // Enable the per-app debug log file from here so early lines (written
            // on this thread before the worker starts) land in it.
            flog_init(app_name);
            gj_init_lsplant(env);

            // Step-1b probe: hook Instrumentation.callApplicationOnCreate
            // right here, before ActivityThread.main starts -- the worker's
            // discovery-based Application.onCreate hook races the main
            // thread and misses ~half of launches. Log-only; non-fatal.
            JB_early_instrumentation_hook(env);
        }

        if (!check_and_inject(app_name)) {
            this->api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
        }
    }

 private:
    Api *api;
    JNIEnv *env;
    bool block_system_ = false;
};

extern "C" __attribute__((visibility("default")))
void zygisk_module_entry(zygisk::internal::api_table *table, JNIEnv *env) {
    zygisk::internal::entry_impl<GumModule>(table, env);
}
