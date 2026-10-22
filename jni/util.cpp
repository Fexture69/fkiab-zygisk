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
    snprintf(g_flog_path, sizeof(g_flog_path), "%s/fkiab.log", p);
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
