#ifndef GUMJS_LOG_H
#define GUMJS_LOG_H

#include <android/log.h>

#define LOG_TAG "Fkiab"

// FKIAB_DEBUG=1 (default/debug builds, set by build.ps1) -> logcat output.
// Release builds compile every log call site out entirely: the macros
// expand to nothing, so no format strings, arguments or calls from log
// statements ever reach the binary. There is no runtime log switch.
#ifdef FKIAB_DEBUG
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#else
#define LOGD(...) ((void)0)
#define LOGW(...) ((void)0)
#define LOGE(...) ((void)0)
#define LOGI(...) ((void)0)
#endif

#endif  // GUMJS_LOG_H
