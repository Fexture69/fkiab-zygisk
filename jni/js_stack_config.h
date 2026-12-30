#pragma once

#include <cstddef>
#include <utility>

namespace fkiab {

// QuickJS default runtime stack limit (JS_DEFAULT_STACK_SIZE = 256 KiB).
inline constexpr size_t kJsDefaultQuickJsStackSize = 256u * 1024u;

// Raised QuickJS max stack size (1 MiB — 4x default, safely inside the 2 MiB
// native OS thread stack).
inline constexpr size_t kJsMaxStackSize = 1024u * 1024u;

// Native OS thread stack size (2 MiB) for the JS loop thread, inject worker
// thread, and main-context message pump thread.
inline constexpr size_t kNativeWorkerStackSize = 2u * 1024u * 1024u;

// Clamp any requested native thread stack size up to at least
// kNativeWorkerStackSize (0 means "use OS default", which on bionic is 1 MiB).
inline constexpr size_t effective_native_stack_size(size_t requested) {
    return requested < kNativeWorkerStackSize ? kNativeWorkerStackSize : requested;
}

// Apply a QuickJS stack limit to a JSRuntime pointer via the supplied setter
// callback. Returns the applied limit, or 0 if rt is null.
template <typename SetStackFn>
inline size_t apply_js_stack_limit(void *rt, SetStackFn &&set_fn,
                                   size_t limit = kJsMaxStackSize) {
    if (rt == nullptr) {
        return 0;
    }
    std::forward<SetStackFn>(set_fn)(rt, limit);
    return limit;
}

}  // namespace fkiab
