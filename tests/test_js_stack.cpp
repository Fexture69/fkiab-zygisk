// Host-runnable unit tests for jni/js_stack_config.h:
//   - Stack size constants (QuickJS default, raised 1 MiB limit, 2 MiB OS stack)
//   - effective_native_stack_size clamping
//   - apply_js_stack_limit null handling and callback invocation
//   - Simulated tight-loop billing hook workload (~320 KiB JS stack across
//     nested ArrayList.$new(), BillingResult.newBuilder(), and ProductDetails
//     construction): overflows under 256 KiB default, succeeds under 1 MiB.

#include <cassert>
#include <cstddef>
#include <cstdio>

#include "js_stack_config.h"

namespace {

struct FakeJSRuntime {
    size_t max_stack_size = fkiab::kJsDefaultQuickJsStackSize;
    size_t cur_stack_used = 0;
    size_t peak_stack_used = 0;
    bool overflowed = false;

    bool push_frame(size_t frame_bytes) {
        cur_stack_used += frame_bytes;
        if (cur_stack_used > peak_stack_used) {
            peak_stack_used = cur_stack_used;
        }
        if (cur_stack_used > max_stack_size) {
            overflowed = true;
            return false;
        }
        return true;
    }

    void pop_frame(size_t frame_bytes) {
        assert(cur_stack_used >= frame_bytes);
        cur_stack_used -= frame_bytes;
    }

    void reset_execution() {
        cur_stack_used = 0;
        peak_stack_used = 0;
        overflowed = false;
    }
};

void fake_set_max_stack_size(void *rt, size_t limit) {
    static_cast<FakeJSRuntime *>(rt)->max_stack_size = limit;
}

// Simulates nested QuickJS frames produced by tight-loop Java.use() billing
// hook invocations:
//   - ArrayList.$new() + add() proxy frames
//   - BillingResult.newBuilder().setResponseCode().build() chained frames
//   - ProductDetails construction + offer/pricing phase decoding frames
// With depth = 20 nested proxy/callback hops at 16 KiB per hop, peak stack
// demand is 320 KiB (+ 8 KiB outer hook frame = 328 KiB), exceeding QuickJS's
// 256 KiB default while comfortably fitting inside the 1 MiB raised limit.
bool run_billing_hook_frames(FakeJSRuntime &rt, int depth) {
    // ArrayList.$new() wrapper frame (4 KiB)
    constexpr size_t kArrayListNewFrame = 4u * 1024u;
    // BillingResult.newBuilder() chained builder frame (4 KiB)
    constexpr size_t kBillingResultBuilderFrame = 4u * 1024u;
    // ProductDetails JSON/JNI bridge construction frame (8 KiB)
    constexpr size_t kProductDetailsFrame = 8u * 1024u;

    if (!rt.push_frame(kArrayListNewFrame)) return false;
    if (!rt.push_frame(kBillingResultBuilderFrame)) {
        rt.pop_frame(kArrayListNewFrame);
        return false;
    }
    if (!rt.push_frame(kProductDetailsFrame)) {
        rt.pop_frame(kBillingResultBuilderFrame);
        rt.pop_frame(kArrayListNewFrame);
        return false;
    }

    bool ok = true;
    if (depth > 1) {
        ok = run_billing_hook_frames(rt, depth - 1);
    }

    rt.pop_frame(kProductDetailsFrame);
    rt.pop_frame(kBillingResultBuilderFrame);
    rt.pop_frame(kArrayListNewFrame);
    return ok;
}

bool simulate_billing_hook_workload(FakeJSRuntime &rt) {
    rt.reset_execution();
    constexpr size_t kOuterDispatchFrame = 8u * 1024u;
    if (!rt.push_frame(kOuterDispatchFrame)) return false;

    // 20 nested billing-hook JS->Java proxy hops * 16 KiB = 320 KiB + 8 KiB = 328 KiB
    bool ok = run_billing_hook_frames(rt, 20);
    rt.pop_frame(kOuterDispatchFrame);
    return ok && !rt.overflowed;
}

void test_constants() {
    assert(fkiab::kJsDefaultQuickJsStackSize == 256u * 1024u);
    assert(fkiab::kJsMaxStackSize >= 1024u * 1024u);
    assert(fkiab::kNativeWorkerStackSize >= 2u * fkiab::kJsMaxStackSize);
}

void test_effective_native_stack_size() {
    assert(fkiab::effective_native_stack_size(0) == fkiab::kNativeWorkerStackSize);
    assert(fkiab::effective_native_stack_size(64u * 1024u) == fkiab::kNativeWorkerStackSize);
    assert(fkiab::effective_native_stack_size(fkiab::kNativeWorkerStackSize - 1u) ==
           fkiab::kNativeWorkerStackSize);
    assert(fkiab::effective_native_stack_size(fkiab::kNativeWorkerStackSize) ==
           fkiab::kNativeWorkerStackSize);
    assert(fkiab::effective_native_stack_size(4u * 1024u * 1024u) == 4u * 1024u * 1024u);
}

void test_apply_js_stack_limit_null() {
    bool called = false;
    size_t applied = fkiab::apply_js_stack_limit(nullptr, [&](void *, size_t) {
        called = true;
    });
    assert(applied == 0);
    assert(!called);
}

void test_billing_workload_overflow_then_pass() {
    FakeJSRuntime rt;
    assert(rt.max_stack_size == fkiab::kJsDefaultQuickJsStackSize);

    // Pre-fix (256 KiB): tight-loop billing hook workload MUST overflow.
    bool ok_before = simulate_billing_hook_workload(rt);
    assert(!ok_before);
    assert(rt.overflowed);

    // Apply raised QuickJS stack limit (1 MiB).
    size_t applied = fkiab::apply_js_stack_limit(&rt, fake_set_max_stack_size);
    assert(applied == fkiab::kJsMaxStackSize);
    assert(rt.max_stack_size == fkiab::kJsMaxStackSize);
    assert(rt.max_stack_size == 1048576u);

    // Post-fix (1 MiB): exact same workload MUST pass without overflow.
    bool ok_after = simulate_billing_hook_workload(rt);
    assert(ok_after);
    assert(!rt.overflowed);
    assert(rt.peak_stack_used >= 320u * 1024u);
    assert(rt.cur_stack_used == 0);
}

}  // namespace

int main() {
    test_constants();
    test_effective_native_stack_size();
    test_apply_js_stack_limit_null();
    test_billing_workload_overflow_then_pass();
    std::printf("test_js_stack: ALL PASSED (default=%zu, max=%zu, worker=%zu)\n",
                fkiab::kJsDefaultQuickJsStackSize,
                fkiab::kJsMaxStackSize,
                fkiab::kNativeWorkerStackSize);
    return 0;
}
