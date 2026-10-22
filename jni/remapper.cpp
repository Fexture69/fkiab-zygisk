#include "remapper.h"

#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "log.h"

struct PROCMAPSINFO {
    uintptr_t start{0};
    uintptr_t end{0};
    uintptr_t offset{0};
    uint8_t perms{0};
    ino_t inode{0};
    std::string dev;
    std::string path;
};

static std::vector<PROCMAPSINFO> get_modules_by_match(std::string const &needle) {
    std::string process_maps_locations = "/proc/self/maps";

    std::vector<PROCMAPSINFO> maps;

    char buffer[1024];
    FILE *fp = fopen(process_maps_locations.c_str(), "re");

    if (fp == nullptr) {
        return maps;
    }

    while (fgets(buffer, sizeof(buffer), fp)) {
        if (strstr(buffer, needle.c_str())) {
            PROCMAPSINFO info{};
            char perms[16] = {0};
            char path[512] = {0};
            char dev[32] = {0};

            int matched = sscanf(
                buffer,
                "%" SCNxPTR "-%" SCNxPTR " %15s %" SCNxPTR " %31s %ld %511s",
                &info.start, &info.end, perms, &info.offset, dev, &info.inode, path);

            if (matched >= 6) {
                info.perms = 0;
                if (strchr(perms, 'r')) info.perms |= PROT_READ;
                if (strchr(perms, 'w')) info.perms |= PROT_WRITE;
                if (strchr(perms, 'x')) info.perms |= PROT_EXEC;

                info.dev = dev;
                info.path = (matched >= 7) ? path : "";

                maps.push_back(info);
            }
        }
    }

    fclose(fp);

    return maps;
}

// Pure-anon remap: integrity checkers detect memfd-backed self-remaps
// (crash ~20s post-launch); plain anonymous swaps do not trip them.
// For executable segments final protections are set on the temp mapping
// BEFORE the swap: after mremap returns, execution continues inside the
// replaced range, so it must already carry its final prot (no trampoline).
static void do_remap(std::string const &needle) {
    std::vector<PROCMAPSINFO> maps = get_modules_by_match(needle);
    if (maps.empty()) {
        return;
    }

    LOGI("Remapping %s (%zu segments)", needle.c_str(), maps.size());

    int64_t page_size_conf = sysconf(_SC_PAGESIZE);
    size_t page_size = (page_size_conf > 0) ? static_cast<size_t>(page_size_conf) : 4096;

    for (const auto &info : maps) {
        if (info.end <= info.start) continue;

        uintptr_t aligned_start = info.start & ~(page_size - 1);
        uintptr_t aligned_end = (info.end + page_size - 1) & ~(page_size - 1);
        size_t aligned_size = aligned_end - aligned_start;

        void *address = reinterpret_cast<void *>(aligned_start);

        if ((info.perms & PROT_READ) == 0) {
            mprotect(address, aligned_size, PROT_READ);
        }

        int final_perms = (info.perms != 0) ? info.perms : PROT_READ;

        void *map = mmap(nullptr, aligned_size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        if (map == MAP_FAILED) {
            LOGE("Failed to allocate anonymous memory for %s: %s", info.path.c_str(), strerror(errno));
            continue;
        }

        std::memmove(map, address, aligned_size);

        // ksurusda-style pure-anon swap. For executable segments set final
        // protections on the temp mapping BEFORE the swap: after mremap
        // returns, execution continues inside the replaced range, so it must
        // already carry its final prot (no post-swap mprotect window).
        if (mprotect(map, aligned_size, final_perms) != 0) {
            LOGE("tmp mprotect failed for %s: %s", info.path.c_str(), strerror(errno));
            munmap(map, aligned_size);
            continue;
        }

        void *remapped = mremap(map, aligned_size, aligned_size, MREMAP_MAYMOVE | MREMAP_FIXED, address);
        if (remapped == MAP_FAILED) {
            LOGE("Failed to mremap %s: %s", info.path.c_str(), strerror(errno));
            munmap(map, aligned_size);
            continue;
        }

        if (final_perms & PROT_EXEC) {
            __builtin___clear_cache((char *)address, (char *)address + aligned_size);
        }
        LOGI("Remapped segment [%" PRIxPTR "-%" PRIxPTR "] (%s)", aligned_start, aligned_end, info.path.c_str());
    }

    LOGI("Remap completed for %s", needle.c_str());
}

void remap_lib(std::string lib_path) {
    std::string lib_name = lib_path.substr(lib_path.find_last_of("/\\") + 1);
    do_remap(lib_name);
}

void remap_lib_full(std::string const &full_path) {
    do_remap(full_path);
}

// Remap only segments belonging to the same file (inode+dev) as `addr`.
// Path matching would also hit ART's own /memfd:jit-cache regions; inode
// uniquely identifies our mapping.
void remap_self_by_addr(void *addr) {
    uintptr_t needle = (uintptr_t)addr;

    FILE *fp = fopen("/proc/self/maps", "re");
    if (fp == nullptr) return;

    char buffer[1024];
    ino_t self_ino = 0;
    std::string self_dev;

    while (fgets(buffer, sizeof(buffer), fp)) {
        uintptr_t start = 0, end = 0, offset = 0;
        char perms[16] = {0};
        char dev[32] = {0};
        unsigned long ino = 0;
        char path[512] = {0};

        int m = sscanf(buffer,
                       "%" SCNxPTR "-%" SCNxPTR " %15s %" SCNxPTR " %31s %lu %511[^\n]",
                       &start, &end, perms, &offset, dev, &ino, path);
        if (m < 6) continue;
        if (needle >= start && needle < end) {
            self_ino = (ino_t)ino;
            self_dev = dev;
            break;
        }
    }
    fclose(fp);

    if (self_ino == 0) {
        LOGE("remap_self_by_addr: no map for %p", addr);
        return;
    }

    LOGI("remap_self_by_addr: %p ino=%lu dev=%s", addr, (unsigned long)self_ino, self_dev.c_str());

    fp = fopen("/proc/self/maps", "re");
    if (fp == nullptr) return;

    std::vector<PROCMAPSINFO> maps;
    while (fgets(buffer, sizeof(buffer), fp)) {
        uintptr_t start = 0, end = 0, offset = 0;
        char perms[16] = {0};
        char dev[32] = {0};
        unsigned long ino = 0;
        char path[512] = {0};

        int m = sscanf(buffer,
                       "%" SCNxPTR "-%" SCNxPTR " %15s %" SCNxPTR " %31s %lu %511[^\n]",
                       &start, &end, perms, &offset, dev, &ino, path);
        if (m < 6) continue;
        if ((ino_t)ino != self_ino) continue;
        if (self_dev != dev) continue;

        PROCMAPSINFO info{};
        info.start = start;
        info.end = end;
        info.offset = offset;
        info.perms = 0;
        if (strchr(perms, 'r')) info.perms |= PROT_READ;
        if (strchr(perms, 'w')) info.perms |= PROT_WRITE;
        if (strchr(perms, 'x')) info.perms |= PROT_EXEC;
        info.inode = (ino_t)ino;
        info.dev = dev;
        info.path = (m >= 7) ? path : "";
        maps.push_back(info);
    }
    fclose(fp);

    if (maps.empty()) {
        LOGE("remap_self_by_addr: no segments for ino=%lu", (unsigned long)self_ino);
        return;
    }

    LOGI("Remapping self ino=%lu (%zu segments)", (unsigned long)self_ino, maps.size());

    int64_t page_size_conf = sysconf(_SC_PAGESIZE);
    size_t page_size = (page_size_conf > 0) ? static_cast<size_t>(page_size_conf) : 4096;

    for (const auto &info : maps) {
        if (info.end <= info.start) continue;

        uintptr_t aligned_start = info.start & ~(page_size - 1);
        uintptr_t aligned_end = (info.end + page_size - 1) & ~(page_size - 1);
        size_t aligned_size = aligned_end - aligned_start;

        void *address = reinterpret_cast<void *>(aligned_start);

        if ((info.perms & PROT_READ) == 0) {
            mprotect(address, aligned_size, PROT_READ);
        }

        int final_perms = (info.perms != 0) ? info.perms : PROT_READ;

        void *map = mmap(nullptr, aligned_size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        if (map == MAP_FAILED) {
            LOGE("Failed to allocate anonymous memory: %s", strerror(errno));
            continue;
        }

        std::memmove(map, address, aligned_size);

        // ksurusda-style pure-anon swap (see do_remap): set final prot on the
        // temp mapping before the swap so self-overlapping exec segments stay
        // executable across mremap without a trampoline.
        if (mprotect(map, aligned_size, final_perms) != 0) {
            LOGE("tmp mprotect failed for self segment: %s", strerror(errno));
            munmap(map, aligned_size);
            continue;
        }

        void *remapped = mremap(map, aligned_size, aligned_size, MREMAP_MAYMOVE | MREMAP_FIXED, address);
        if (remapped == MAP_FAILED) {
            LOGE("Failed to mremap self segment: %s", strerror(errno));
            munmap(map, aligned_size);
            continue;
        }

        if (final_perms & PROT_EXEC) {
            __builtin___clear_cache((char *)address, (char *)address + aligned_size);
        }
        LOGI("Remapped self segment [%" PRIxPTR "-%" PRIxPTR "]", aligned_start, aligned_end);
    }

    LOGI("Remap self completed for ino=%lu", (unsigned long)self_ino);
}

