#include "util.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <xdl.h>

bool g_vlog = false;

#ifdef FKIAB_DEBUG

#include "log.h"

static char g_flog_path[512] = {0};

void flog_init(const std::string &app_name) {
    int uid = (int)(getuid() / 100000);
    char p[512];
    snprintf(p, sizeof(p), "/data/user/%d/%s/files", uid, app_name.c_str());
    struct stat st;
    if (stat(p, &st) != 0)
        snprintf(p, sizeof(p), "/data/data/%s/files", app_name.c_str());
    // Own file name (KF_DEBUG_LOG from config/project.conf): the fkiab Xposed
    // module writes its own log into the same <apk data dir>/files dir, and
    // sharing the name would interleave two modules in one file.
    snprintf(g_flog_path, sizeof(g_flog_path), "%s/" KF_DEBUG_LOG, p);
}

void flog_write(const char *data, int len) {
    if (!g_flog_path[0] || len <= 0) return;
    int fd = open(g_flog_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return;
    write(fd, data, (size_t)len);
    close(fd);
}

void flog(const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    if (g_flog_path[0]) flog_write(b, n);
    // Mirror every line to logcat so debug builds show the full stream in
    // both sinks (file may be unavailable before flog_init).
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "%.*s", n, b);
}

// Script-console line: the file keeps the old "<prefix>: <msg>\n" format, but
// the logcat mirror carries the JS tag and only the message -- the tag already
// names the channel, and the app's Log page separates the streams by tag.
static void flog_js_line(int prio, const char *prefix, const char *fmt, va_list ap) {
    char b[512];
    int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
    if (n <= 0) return;
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    b[n] = '\0';
    while (n > 0 && (b[n - 1] == '\n' || b[n - 1] == '\r')) b[--n] = '\0';
    char line[544];
    int m = snprintf(line, sizeof(line), "%s: %s\n", prefix, b);
    if (m > 0) {
        if (m > (int)sizeof(line) - 1) m = (int)sizeof(line) - 1;
        if (g_flog_path[0]) flog_write(line, m);
    }
    __android_log_print(prio, LOG_TAG_JS, "%s", b);
}

void flog_js(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    flog_js_line(ANDROID_LOG_INFO, "js", fmt, ap);
    va_end(ap);
}

void flog_js_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    flog_js_line(ANDROID_LOG_ERROR, "js error", fmt, ap);
    va_end(ap);
}

#endif  // FKIAB_DEBUG

void *gj_sym(const char *libname, const char *symbol) {
    void *p = dlsym(RTLD_DEFAULT, symbol);
    if (p) return p;
    if (!libname) return nullptr;
    void *h = xdl_open(libname, XDL_TRY_FORCE_LOAD);
    if (!h) {
        flog("gj_sym: xdl_open(%s) failed for %s\n", libname, symbol);
        return nullptr;
    }
    p = xdl_sym(h, symbol, nullptr);
    if (!p) {
        flog("gj_sym: xdl_sym miss %s in %s\n", symbol, libname);
        return nullptr;
    }
    flog("gj_sym: %s resolved via xdl(%s) -> %p\n", symbol, libname, p);
    return p;
}
