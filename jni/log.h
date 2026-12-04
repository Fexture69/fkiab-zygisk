#ifndef GUMJS_LOG_H
#define GUMJS_LOG_H

#include <android/log.h>

// Log tags come from config/project.conf (build.ps1 bakes them into the
// generated header). The native tag is unique to this module -- the fkiab
// Xposed module on the same device logs under 'FKIAB' and the companion
// app's Log page filters on these tags, so the two modules' native lines
// never mix. The script-console tag is the config's tag_js (FKIAB-JS):
// every line a script prints with console.log/error carries it, in debug
// (flog_js mirror, util.cpp) and release (the JSLOG macros below) alike.
#include "project_paths_gen.h"

#define LOG_TAG KF_TAG_NATIVE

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

// Script-console channel: in debug builds flog_js/flog_js_error (util) mirror
// every script line to logcat under LOG_TAG_JS; these macros are what that
// channel becomes once flog is compiled out -- the only live signal from
// inside the script. Reached exclusively through flog_js()/flog_js_error().
#define LOG_TAG_JS KF_TAG_JS
#ifndef FKIAB_DEBUG
#define JSLOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG_JS, __VA_ARGS__)
#define JSLOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG_JS, __VA_ARGS__)
#else
#define JSLOGI(...) ((void)0)
#define JSLOGE(...) ((void)0)
#endif

#endif  // GUMJS_LOG_H
