#include <jni.h>
#include <unistd.h>

#include "log.h"
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

class StubModule : public zygisk::ModuleBase {
 public:
    void onLoad(Api *api, JNIEnv *env) override {
        this->api = api;
        this->env = env;
        LOGI("v7a stub onload pid=%d", getpid());
    }

    void postAppSpecialize(const AppSpecializeArgs *args) override {
        (void)args;
        if (this->api) {
            this->api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
        }
    }

 private:
    Api *api;
    JNIEnv *env;
};

extern "C" __attribute__((visibility("default")))
void zygisk_module_entry(zygisk::internal::api_table *table, JNIEnv *env) {
    zygisk::internal::entry_impl<StubModule>(table, env);
}
