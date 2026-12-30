#include "inject.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdarg>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <link.h>
#include <new>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "child_gating.h"
#include "config.h"
#include "gum_runner.h"
#include "java_bridge.h"
#include "js_stack_config.h"
#include "log.h"
#include "project_paths.h"
#include "remapper.h"
#include "util.h"
#include "xdl.h"

static std::string get_process_name() {
    std::ifstream file("/proc/self/cmdline");
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

static bool wait_for_init(std::string const &app_name) {
    LOGI("Wait for process to complete init for %s", app_name.c_str());

    constexpr int max_retries = 500;
    int retries = 0;
    while (get_process_name().find(app_name) == std::string::npos) {
        if (++retries >= max_retries) {
            LOGW("Process init wait timed out for %s, proceeding anyway", app_name.c_str());
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    LOGI("Process init completed for %s", app_name.c_str());
    return true;
}

static void delay_start_up(uint64_t start_up_delay_ms) {
    if (start_up_delay_ms <= 0) {
        return;
    }

    LOGI("Waiting for configured start up delay %" PRIu64 "ms", start_up_delay_ms);

    int countdown = 0;
    uint64_t delay = start_up_delay_ms;

    for (int i = 0; i < 10 && delay > 1000; i++) {
        delay -= 1000;
        countdown++;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(delay));

    for (int i = countdown; i > 0; i--) {
        LOGI("Injecting libs in %d seconds", i);
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

static bool copy_file(const char *src, const char *dst) {
    int in_fd = open(src, O_RDONLY | O_CLOEXEC);
    if (in_fd < 0) {
        LOGE("stage: open src failed: %s", src);
        return false;
    }

    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0700);
    if (out_fd < 0) {
        LOGE("stage: open dst failed: %s", dst);
        close(in_fd);
        return false;
    }

    char buf[65536];
    ssize_t n;
    while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
        if (write(out_fd, buf, static_cast<size_t>(n)) != n) {
            LOGE("stage: write failed for %s", dst);
            close(in_fd);
            close(out_fd);
            return false;
        }
    }

    close(in_fd);
    close(out_fd);
    return true;
}

static std::string get_app_code_cache_dir(const std::string &app_name) {
    uid_t uid = getuid();
    int user_id = static_cast<int>(uid / 100000);

    std::vector<std::string> candidate_bases = {
        "/data/user/" + std::to_string(user_id) + "/" + app_name,
        "/data/user_de/" + std::to_string(user_id) + "/" + app_name,
        "/data/data/" + app_name,
        "/data/user/0/" + app_name,
        "/data/user_de/0/" + app_name
    };

    struct stat st;
    for (const auto &base : candidate_bases) {
        std::string code_cache = base + "/code_cache";
        if (stat(code_cache.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            return code_cache;
        }
        if (stat(base.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            if (mkdir(code_cache.c_str(), 0700) == 0 || errno == EEXIST) {
                return code_cache;
            }
        }
    }

    return candidate_bases[0] + "/code_cache";
}

static std::string stage_gadget(const std::string &app_name, const std::string &src_lib_path) {
    std::string base_dir = get_app_code_cache_dir(app_name);
    mkdir(base_dir.c_str(), 0700);

    std::string stage_dir = base_dir + "/.kr_stage";
    mkdir(stage_dir.c_str(), 0700);

    size_t slash = src_lib_path.rfind('/');
    std::string lib_name = (slash == std::string::npos) ? src_lib_path : src_lib_path.substr(slash + 1);
    std::string cfg_name = lib_name;
    size_t dot = cfg_name.rfind(".so");
    if (dot != std::string::npos) cfg_name.insert(dot, ".config");

    std::string src_dir = (slash == std::string::npos) ? "." : src_lib_path.substr(0, slash);
    std::string src_cfg  = src_dir + "/" + cfg_name;
    std::string dst_lib  = stage_dir + "/" + lib_name;
    std::string dst_cfg  = stage_dir + "/" + cfg_name;

    LOGI("Staging gadget: %s -> %s", src_lib_path.c_str(), dst_lib.c_str());

    if (!copy_file(src_lib_path.c_str(), dst_lib.c_str())) {
        return "";
    }

    copy_file(src_cfg.c_str(), dst_cfg.c_str());
    return dst_lib;
}

static void unlink_staged(const std::string &staged_lib_path) {
    unlink(staged_lib_path.c_str());

    std::string cfg = staged_lib_path;
    size_t dot = cfg.rfind(".so");
    if (dot != std::string::npos) cfg.insert(dot, ".config");
    unlink(cfg.c_str());

    size_t slash = staged_lib_path.rfind('/');
    if (slash != std::string::npos) {
        std::string parent_dir = staged_lib_path.substr(0, slash);
        if (parent_dir.find(".kr_stage") != std::string::npos) {
            rmdir(parent_dir.c_str());
        }
    }

    LOGI("Staged files removed");
}

// The linker puts the section header table (e_shoff..e_shoff+shnum*shentsize)
// after all PT_LOAD file ranges, i.e. in the unmapped inter-segment gap of the
// load base. Parsers that read shdrs through the load base -- frida/gum
// Module.enumerateExports does exactly base+e_shoff once the staged path is
// (deleted) and the backing file can no longer be opened -- walk into the gap
// and SIGSEGV (fault at base+e_shoff, SEGV_ACCERR/MAPERR). Mirror the shdr
// page(s) from the staged file into the gap while the file still exists; the
// mapping survives the unlink.
static void map_elf_shdr_tail(std::string const &lib_path) {
    LOGI("elf shdr tail: enter %s", lib_path.c_str());
    int fd = open(lib_path.c_str(), O_RDONLY);
    if (fd < 0) {
        LOGW("elf shdr tail: open failed errno=%d", errno);
        return;
    }

    unsigned char eh[64];
    ssize_t got = pread(fd, eh, sizeof(eh), 0);
    if (got != 64 || eh[0] != 0x7f || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F' ||
        eh[4] != 2 || eh[5] != 1) {
        LOGW("elf shdr tail: not elf64le got=%zd", got);
        close(fd);
        return;
    }

    uint64_t e_shoff = 0;
    for (int i = 0; i < 8; i++) e_shoff |= (uint64_t)eh[40 + i] << (8 * i);
    uint16_t e_shentsize = (uint16_t)(eh[58] | (eh[59] << 8));
    uint16_t e_shnum = (uint16_t)(eh[60] | (eh[61] << 8));
    if (e_shoff == 0 || e_shentsize == 0 || e_shnum == 0) {
        LOGW("elf shdr tail: no shdr shoff=0x%" PRIx64 " entsz=%u num=%u",
             e_shoff, e_shentsize, e_shnum);
        close(fd);
        return;
    }

    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        LOGW("elf shdr tail: fstat failed");
        close(fd);
        return;
    }
    uint64_t tail_end = e_shoff + (uint64_t)e_shentsize * (uint64_t)e_shnum;
    if (tail_end > (uint64_t)st.st_size) tail_end = (uint64_t)st.st_size;
    if (tail_end <= e_shoff) {
        LOGW("elf shdr tail: empty tail");
        close(fd);
        return;
    }

    // Load base = first /proc/self/maps line naming this path. Injected paths
    // come in as /data/user/0/... while maps canonicalizes to /data/data/...
    // (and vice versa) -- try both spellings.
    std::vector<std::string> needles{lib_path};
    if (lib_path.rfind("/data/user/0", 0) == 0) {
        needles.push_back("/data/data" + lib_path.substr(strlen("/data/user/0")));
    } else if (lib_path.rfind("/data/data", 0) == 0) {
        needles.push_back("/data/user/0" + lib_path.substr(strlen("/data/data")));
    }

    uintptr_t base = 0;
    {
        FILE *fp = fopen("/proc/self/maps", "re");
        if (!fp) {
            LOGW("elf shdr tail: fopen maps failed");
            close(fd);
            return;
        }
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            if (base != 0) break;
            std::string sline(line);
            for (auto const &needle : needles) {
                if (sline.find(needle) == std::string::npos) continue;
                unsigned long s = 0, e = 0;
                if (sscanf(line, "%lx-%lx", &s, &e) == 2) base = (uintptr_t)s;
                break;
            }
        }
        fclose(fp);
    }
    if (base == 0) {
        LOGW("elf shdr tail: no maps line for %s", lib_path.c_str());
        close(fd);
        return;
    }

    uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    uint64_t first = e_shoff & ~(page - 1);
    uint64_t last = (tail_end + page - 1) & ~(page - 1);
    if (last > first && (last - first) / page > 8) {
        LOGW("elf shdr tail: cap abort pages=%" PRIu64, (last - first) / page);
        close(fd);  // corrupt header sanity cap
        return;
    }

    int mapped = 0;
    FILE *maps = fopen("/proc/self/maps", "re");
    for (uint64_t off = first; off < last; off += page) {
        uintptr_t va = base + (uintptr_t)off;

        // The bionic linker maps ELF p_align padding as PROT_NONE guard VMAs,
        // so the shdr tail page is often "occupied" by an inaccessible guard.
        // Replace guards with the file-backed page; skip only if readable.
        bool covered = false;
        bool readable = false;
        uintptr_t occ_s = 0, occ_e = 0;
        if (maps) {
            long pos = ftell(maps);
            char line[512];
            while (fgets(line, sizeof(line), maps)) {
                unsigned long s = 0, e = 0;
                char perms[5] = {};
                if (sscanf(line, "%lx-%lx %4s", &s, &e, perms) == 3 &&
                    va >= (uintptr_t)s && va < (uintptr_t)e) {
                    covered = true;
                    readable = (perms[0] == 'r');
                    occ_s = (uintptr_t)s;
                    occ_e = (uintptr_t)e;
                    break;
                }
            }
            fseek(maps, pos, SEEK_SET);
        }
        if (covered && readable) {
            LOGI("elf shdr tail: page 0x%lx already readable [0x%lx-0x%lx]",
                 (unsigned long)va, (unsigned long)occ_s, (unsigned long)occ_e);
            continue;
        }
        if (covered) {
            LOGW("elf shdr tail: replacing guard VMA [0x%lx-0x%lx] at 0x%lx",
                 (unsigned long)occ_s, (unsigned long)occ_e, (unsigned long)va);
        }

        if (mmap((void *)va, (size_t)page, PROT_READ,
                 MAP_PRIVATE | MAP_FIXED, fd, (off_t)off) == MAP_FAILED) {
            LOGW("elf shdr tail: mmap 0x%lx failed errno=%d", (unsigned long)va, errno);
        } else {
            mapped++;
        }
    }
    if (maps) fclose(maps);
    close(fd);

    LOGI("elf shdr tail: done mapped=%d shoff=0x%" PRIx64 " shnum=%u base=0x%lx",
         mapped, e_shoff, e_shnum, (unsigned long)base);
}

void inject_lib(std::string const &lib_path, std::string const &logContext, bool remap) {
    void *handle = xdl_open(lib_path.c_str(), XDL_TRY_FORCE_LOAD);
    if (handle) {
        LOGI("%sInjected %s with handle %p (xdl_open)", logContext.c_str(), lib_path.c_str(), handle);
        map_elf_shdr_tail(lib_path);
        if (remap) remap_lib(lib_path);
        else LOGI("%sremap skipped (remap=false) for %s", logContext.c_str(), lib_path.c_str());
        return;
    }

    auto xdl_err = dlerror();
    handle = dlopen(lib_path.c_str(), RTLD_NOW);
    if (handle) {
        LOGI("%sInjected %s with handle %p (dlopen fallback)", logContext.c_str(), lib_path.c_str(), handle);
        map_elf_shdr_tail(lib_path);
        if (remap) remap_lib(lib_path);
        else LOGI("%sremap skipped (remap=false) for %s", logContext.c_str(), lib_path.c_str());
        return;
    }

    LOGE("%sFailed to inject %s (xdl_open): %s", logContext.c_str(), lib_path.c_str(), xdl_err ? xdl_err : "unknown");
    LOGE("%sFailed to inject %s (dlopen): %s",   logContext.c_str(), lib_path.c_str(), dlerror());
}

// Stage a module-shipped library into the app's own code_cache (readable and
// executable by this uid, unlike /data/adb and unlike a raw /data/local/tmp
// .so), open it, hide it from /proc/self/maps and drop the staged copy. The
// mapping outlives the unlink, so the handle stays valid for the process.
void *stage_and_open(std::string const &src_lib_path, std::string const &logContext, bool remap, bool *used_xdl) {
    std::string app_name = get_process_name();
    app_name = app_name.c_str();  // /proc/self/cmdline is NUL-separated
    // Base package only — data dirs (code_cache) exist for "pkg", not "pkg:sub".
    auto colon = app_name.find(':');
    if (colon != std::string::npos) app_name.erase(colon);

    std::string staged = stage_gadget(app_name, src_lib_path);
    std::string path = staged.empty() ? src_lib_path : staged;

    dlerror();
    void *handle = xdl_open(path.c_str(), XDL_TRY_FORCE_LOAD);
    bool from_xdl = handle != nullptr;
    if (!handle) {
        auto xdl_err = dlerror();
        handle = dlopen(path.c_str(), RTLD_NOW);
        if (!handle) {
            LOGE("%sFailed to open %s (xdl_open): %s", logContext.c_str(),
                 path.c_str(), xdl_err ? xdl_err : "unknown");
            LOGE("%sFailed to open %s (dlopen): %s", logContext.c_str(),
                 path.c_str(), dlerror());
            if (!staged.empty()) unlink_staged(staged);
            return nullptr;
        }
    }
    if (used_xdl) *used_xdl = from_xdl;

    map_elf_shdr_tail(path);
    if (remap) remap_lib(path);
    else LOGI("%sremap skipped (remap=false) for %s", logContext.c_str(), path.c_str());
    if (!staged.empty()) unlink_staged(staged);
    LOGI("%sOpened %s with handle %p (%s)", logContext.c_str(), path.c_str(),
         handle, from_xdl ? "xdl_open" : "dlopen fallback");
    return handle;
}

static void remap_self() {
    flog("remap self by addr\n");
    remap_self_by_addr((void *)&remap_self);
}

static void dgl(const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    flog("%s\n", b);
}

// Replicates gum_try_init_libc_info()'s exact dlfcn chain so the
// "Unable to locate the libc" gum_panic inside gum_run_sync reports which
// stage failed (dlsym vs dladdr vs module enumeration) instead of just
// aborting. Known failure shape: frida-gum #1041, statically-linked gum
// hosted in a zygisk module -- module soinfo hidden from the linker, so
// dlsym's caller-based lookup returns NULL while dladdr still works.
static void diag_dlfcn() {
    dlerror();

    Dl_info di_exit{};
    int r_exit = dladdr((void *)(uintptr_t)exit, &di_exit);
    dgl("diag: dladdr(&exit)=%d fname=%s base=%p", r_exit,
        (r_exit != 0 && di_exit.dli_fname != nullptr) ? di_exit.dli_fname : "-",
        (r_exit != 0) ? di_exit.dli_fbase : nullptr);

    void *p_next = dlsym(RTLD_NEXT, "exit");
    const char *e_next = dlerror();
    dgl("diag: dlsym(RTLD_NEXT,exit)=%p err=%s", p_next, e_next ? e_next : "-");

    void *p_def = dlsym(RTLD_DEFAULT, "exit");
    const char *e_def = dlerror();
    dgl("diag: dlsym(RTLD_DEFAULT,exit)=%p err=%s", p_def, e_def ? e_def : "-");

    Dl_info di{};
    int r_def = (p_def != nullptr) ? dladdr(p_def, &di) : -1;
    dgl("diag: dladdr(default-exit)=%d fname=%s base=%p", r_def,
        (r_def > 0 && di.dli_fname != nullptr) ? di.dli_fname : "-",
        (r_def > 0) ? di.dli_fbase : nullptr);

    Dl_info di_self{};
    int r_self = dladdr((void *)(uintptr_t)&diag_dlfcn, &di_self);
    dgl("diag: dladdr(self)=%d fname=%s base=%p", r_self,
        (r_self > 0 && di_self.dli_fname != nullptr) ? di_self.dli_fname : "-",
        (r_self > 0) ? di_self.dli_fbase : nullptr);

    struct Census {
        int n;
        void *libc_base;
    };
    Census c{0, nullptr};
    dl_iterate_phdr(
        [](struct dl_phdr_info *info, size_t, void *data) -> int {
            Census *c = (Census *)data;
            c->n++;
            if (info->dlpi_name != nullptr && strstr(info->dlpi_name, "libc.so") != nullptr) {
                c->libc_base = (void *)info->dlpi_addr;
            }
            return 0;  // continue — non-zero would stop iteration
        },
        &c);
    dgl("diag: dl_iterate_phdr n=%d libc_base=%p", c.n, c.libc_base);
}

static void inject_libs(target_config cfg, pid_t pid) {
    flog_init(cfg.app_name);
    flog("worker start pid=%d app=%s\n", pid, cfg.app_name.c_str());
    gum_set_package(cfg.app_name.c_str());

    // Step-1 probe: hook Application.onCreate BEFORE anything else on this
    // thread -- especially before wait_for_init's process-rename poll and its
    // unconditional +100ms sleep, which sit directly in the race window
    // against the main thread's callApplicationOnCreate. Discovery polls on
    // its own, so being first here is safe. Log-only callback; a failure is
    // reported and we continue on the old worker path.
    if (JB_early_app_oncreate()) {
        flog("early onCreate hook installed\n");
        LOGI("early onCreate hook installed");
    } else {
        flog("early onCreate hook FAILED (continuing with worker path)\n");
        LOGW("early onCreate hook FAILED (continuing with worker path)");
    }

    wait_for_init(cfg.app_name);
    flog("wait_for_init done\n");

    if (cfg.child_gating.enabled) {
        enable_child_gating(cfg.child_gating);
    }

    if (cfg.kernel_assisted_evasion) {
        LOGI("KSIE enabled for PID: %d", pid);
    }

    delay_start_up(cfg.start_up_delay_ms);

    flog("inject_libs: about to inject %zu libs\n", cfg.injected_libraries.size());
    if (!cfg.injected_libraries.empty()) {
        LOGI("injected libraries: %zu (remap=%s)", cfg.injected_libraries.size(),
             cfg.remap_libraries ? "on" : "off");
    }
    for (auto const &lib_path : cfg.injected_libraries) {
        std::string staged = stage_gadget(cfg.app_name, lib_path);
        std::string inject_path = staged.empty() ? lib_path : staged;

        flog("injecting %s\n", inject_path.c_str());
        inject_lib(inject_path, "", cfg.remap_libraries);
        flog("injected %s\n", inject_path.c_str());

        if (!staged.empty()) {
            unlink_staged(staged);
        }
    }

    // Cloak any anon-exec that appears (glib/v8 leftovers) + rename detector-visible
    // thread comms while the JS engine initializes.
    diag_dlfcn();
    gum_start_thread_sanitizer();

    flog("about to gum_run_sync\n");
    gum_run_sync();
    flog("gum_run_sync returned\n");

    std::this_thread::sleep_for(std::chrono::milliseconds(500));
}

struct InjectWorkerArgs {
    target_config cfg;
    pid_t pid;
};

static void *inject_worker_entry(void *arg) {
    auto *args = static_cast<InjectWorkerArgs *>(arg);
    target_config cfg = std::move(args->cfg);
    pid_t pid = args->pid;
    delete args;
    inject_libs(std::move(cfg), pid);
    return nullptr;
}

bool gum_should_activate(std::string const &app_name) {
    // Runtime allowlist -- ONLY packages listed in the allowlist file are
    // activated (opt-in). One package per line, '#' starts a comment.
    // The installer seeds the file (header comment only) if it is missing.
    std::vector<std::string> packages;
    if (!read_name_list(project_paths().allowlist, packages)) {
        LOGI("activation skipped for %s: missing %s", app_name.c_str(),
             project_paths().allowlist.c_str());
        return false;
    }
    if (std::find(packages.begin(), packages.end(), app_name) != packages.end()) {
        return true;
    }
    LOGI("activation skipped for %s: not in %s", app_name.c_str(),
         project_paths().allowlist.c_str());
    return false;
}

bool check_and_inject(std::string const &app_name) {
    std::string module_dir = project_paths().base;

    std::optional<target_config> cfg = load_config(module_dir, app_name);
    if (!cfg.has_value()) {
        return false;
    }

    pid_t pid = getpid();

    LOGI("App detected: %s", app_name.c_str());
    LOGI("PID: %d", pid);

    auto target_config = cfg.value();
    if (!target_config.enabled) {
        LOGI("Injection disabled for %s", app_name.c_str());
        return false;
    }

    // Set the package synchronously: the oncreate cb (which may fire before
    // the worker thread does anything) needs it to locate scripts/<pkg>.js.
    gum_set_package(app_name.c_str());

    // Hide this module's file-backed mappings BEFORE the app's detectors run.
    // OPTION: remap_module -- default OFF. Some integrity checkers detect the
    // memfd self-remap ~20s after launch and crash the process; inode
    // filtering does not help -- the remap itself is flagged. Other targets
    // run fine without it. Enable per target via config.json
    // "remap_module": true, or globally via <device_base>/remap_module
    // (file content 1/true/yes/on).
    if (target_config.remap_module) {
        remap_self();
    } else {
        LOGI("module self-remap: off (remap_module=false)");
    }

    auto *worker_args = new (std::nothrow) InjectWorkerArgs{std::move(target_config), pid};
    if (worker_args == nullptr) {
        LOGE("Failed to allocate inject worker args");
        return false;
    }

    pthread_attr_t attr;
    bool attr_ok = (pthread_attr_init(&attr) == 0);
    if (attr_ok) {
        pthread_attr_setstacksize(&attr, fkiab::kNativeWorkerStackSize);
    }
    pthread_t inject_thread;
    int rc = pthread_create(&inject_thread, attr_ok ? &attr : nullptr,
                            inject_worker_entry, worker_args);
    if (attr_ok) {
        pthread_attr_destroy(&attr);
    }
    if (rc != 0) {
        LOGE("Failed to create inject worker thread: errno=%d", rc);
        delete worker_args;
        return false;
    }
    pthread_detach(inject_thread);

    return true;
}
