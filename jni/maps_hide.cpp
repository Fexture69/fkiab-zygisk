#include "maps_hide.h"

#include <stdio.h>
#include <string.h>

#include "log.h"
#include "remapper.h"

// Remap matching file-backed mappings so they vanish from /proc/self/maps.
//
// The previous implementation saved content, mmap(MAP_FIXED)-ed anonymous
// pages over the entries, then memcpy-ed the content back. When an entry
// contains the currently executing code (our own r-xp segment), the
// MAP_FIXED zeroes the very instructions about to perform the restore --
// execution of the zero page is UDF -> SIGILL (seen under ReZygisk where
// anonymous-exec mappings are permitted, unlike Magisk where SELinux
// denied them and the bug stayed latent).
//
// The remapper provides the correct primitives: content-preserving
// mremap swaps for non-exec segments, and memfd-backed replacement via
// an external trampoline page for executable segments (remapper.cpp
// kTrampolineCode), so self-overlapping swaps never run from inside the
// range being replaced.
void hide_from_maps(const char *needle) {
    if (!needle || !needle[0]) return;

    LOGI("maps_hide: safe remap of '%s'", needle);
    remap_lib_full(needle);
}

// Link_map hiding DISABLED — dladdr resolves to memfd under Zygisk,
// causing us to unlink the wrong entry and corrupt the linker.
void hide_from_link_map() {
    LOGI("link_map_hide: disabled (unsafe under Zygisk memfd loading)");
}

void hide_module(const char *needle) {
    hide_from_maps(needle);
}
