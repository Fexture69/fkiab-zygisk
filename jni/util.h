#ifndef GUMJS_UTIL_H
#define GUMJS_UTIL_H

#include <string>

#include "log.h"  // logcat sinks; both channels keep their own tag

#ifdef FKIAB_DEBUG

// Debug builds: flog writes one line per call to the per-app log file AND
// mirrors it to logcat (tag KF_TAG_NATIVE). LOG* macros (log.h) are logcat-only.
void flog_init(const std::string &app_name);
void flog(const char *fmt, ...);
void flog_write(const char *data, int len);

// Script-console lines (gum on_message): same file line, but the logcat mirror
// carries the JS tag -- the Log page separates the two channels by tag, so a
// script's console.log must never surface under the module's native tag.
void flog_js(const char *fmt, ...);
void flog_js_error(const char *fmt, ...);

// Verbose per-call tracing (disabled unless g_vlog is set).
extern bool g_vlog;
#define vlog(...) do { if (g_vlog) flog(__VA_ARGS__); } while (0)

#else

// Release builds: no file logging at all. These macros erase every flog
// call site from the binary (arguments are not evaluated, format strings
// are never emitted); there is no runtime log switch. The script-console
// channel stays the one live signal from inside the script, under the JS
// tag (log.h).
#define flog_init(...) ((void)0)
#define flog(...) ((void)0)
#define flog_write(...) ((void)0)
#define flog_js(...) JSLOGI(__VA_ARGS__)
#define flog_js_error(...) JSLOGE(__VA_ARGS__)
#define vlog(...) ((void)0)
extern bool g_vlog;

#endif

// Resolve an export without depending on dlsym(RTLD_DEFAULT): in zygisk-hosted
// processes the global search returns NULL (undefined symbol: X) even for
// symbols that provably exist (frida-gum issue #1041 environment). Tries
// dlsym first, then xdl's ELF-based lookup in libname (e.g. "libart.so").
void *gj_sym(const char *libname, const char *symbol);

#endif  // GUMJS_UTIL_H
