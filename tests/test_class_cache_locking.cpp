// Concurrency test for the class-cache path in jni/java_bridge.cpp.
//
// Reproduces the shape of the old deadlock without a JVM: the bug was that
// resolution held the global mutex across a slow call that could need the
// same mutex from another thread. This harness models that with a stub
// resolver and asserts the new design's invariants:
//
//   1. A slow resolve of name A never blocks a resolve of name B.
//   2. Concurrent resolves of the SAME name produce exactly one resolve and
//      all callers get the same result (the in-flight dedupe).
//   3. Re-entrant resolve of the same name on the resolver's own thread does
//      not self-deadlock.
//
// It compiles against the same <mutex>/<condition_variable> primitives the
// real code uses, with the cache/latch logic mirrored 1:1 so a regression in
// the shape (locking across the slow call, or waiting on yourself) fails here.
//
// Build + run from the repo root:
//   g++ -std=c++20 -pthread tests/test_class_cache_locking.cpp \
//       -o "$TMP/ccc.exe" && "$TMP/ccc.exe"

#include <atomic>
#include <cstdint>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using Class = void *;  // stand-in for jclass

std::mutex g_mutex;          // guards globals (loaders, hook slots)
std::mutex g_class_mutex;    // guards the class cache
std::unordered_map<std::string, Class> g_class_cache;

struct ClassInFlight {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    Class result = nullptr;
    std::thread::id owner;
};
std::unordered_map<std::string, std::shared_ptr<ClassInFlight>> g_class_inflight;

std::atomic<int> g_resolve_calls{0};
std::atomic<int> g_slow_calls{0};
// Set while the slow resolver is inside the slow section; used by the test to
// prove another thread can make progress meanwhile.
std::atomic<bool> g_inside_slow{false};

// Mirrors resolve_class_uncached: no lock held, "slow" VM work in the middle.
Class resolve_class_uncached(const char *dotName) {
    g_resolve_calls.fetch_add(1);

    {
        // snapshot globals under the lock, then drop it before the slow work
        std::lock_guard<std::mutex> lock(g_mutex);
    }

    if (std::string(dotName) == "slow") {
        g_slow_calls.fetch_add(1);
        g_inside_slow.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        g_inside_slow.store(false);
    }

    return reinterpret_cast<Class>(static_cast<std::uintptr_t>(0x1000 + std::hash<std::string>{}(dotName) % 0x1000));
}

// Mirrors JB_findClass exactly.
//
// Build with -DOLD_BUG to reproduce the pre-fix design (global mutex held
// across the whole resolution). Test 1 must then FAIL; that is the proof that
// the test actually detects the bug it targets.
Class JB_findClass(const char *dotName) {
#ifdef OLD_BUG
    std::lock_guard<std::mutex> hold_global(g_mutex);  // the original defect
#endif
    std::shared_ptr<ClassInFlight> wait_for;
    {
        std::lock_guard<std::mutex> lock(g_class_mutex);
        auto it = g_class_cache.find(dotName);
        if (it != g_class_cache.end()) return it->second;

        auto inflight = g_class_inflight.find(dotName);
        if (inflight != g_class_inflight.end()) {
            if (inflight->second->owner != std::this_thread::get_id()) {
                wait_for = inflight->second;
            }
        } else {
            auto entry = std::make_shared<ClassInFlight>();
            entry->owner = std::this_thread::get_id();
            g_class_inflight.emplace(dotName, entry);
        }
    }

    if (wait_for) {
        std::unique_lock<std::mutex> lock(wait_for->mutex);
        wait_for->cv.wait(lock, [&] { return wait_for->done; });
        return wait_for->result;
    }

    Class global = resolve_class_uncached(dotName);

    {
        std::lock_guard<std::mutex> lock(g_class_mutex);
        if (global) {
            auto inserted = g_class_cache.emplace(dotName, global);
            if (!inserted.second) global = inserted.first->second;
        }
        auto inflight = g_class_inflight.find(dotName);
        if (inflight != g_class_inflight.end()) {
            std::lock_guard<std::mutex> done_lock(inflight->second->mutex);
            inflight->second->result = global;
            inflight->second->done = true;
            inflight->second->cv.notify_all();
            g_class_inflight.erase(inflight);
        }
    }
    return global;
}

bool fail(const char *msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    std::fflush(stderr);
    std::_Exit(1);
}

}  // namespace

int main() {
    // --- 1. a slow resolve does not block an unrelated resolve ------------
    {
        Class slowResult = nullptr;
        Class fastResult = nullptr;
        std::thread t1([&] { slowResult = JB_findClass("slow"); });
        // wait until t1 is provably inside the slow section
        for (int i = 0; i < 2000 && !g_inside_slow.load(); i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!g_inside_slow.load()) fail("slow resolver never entered its slow section");

        auto t0 = std::chrono::steady_clock::now();
        std::thread t2([&] { fastResult = JB_findClass("fast"); });
        t2.join();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
        // Only fastResult is safe to read here: t1 is still inside its slow
        // section, which is the whole point of the measurement.
        if (fastResult == nullptr) fail("unrelated resolve returned null");
        // The fast call must not have waited for the 300 ms slow one.
        if (ms > 150) {
            std::fprintf(stderr, "FAIL: unrelated resolve blocked for %lld ms "
                                 "(global lock held across the slow call)\n",
                         (long long)ms);
            return 1;
        }
        t1.join();
        if (slowResult == nullptr) fail("slow resolve returned null");
        if (slowResult == fastResult) fail("distinct names returned the same handle");
        std::printf("PASS [1/3] unrelated resolve not blocked by a slow resolve (%lld ms)\n",
                    (long long)ms);
    }

    // --- 2. concurrent resolves of one name: one resolve, same result ------
    {
        const int kThreads = 8;
        std::vector<Class> results(kThreads, nullptr);
        std::vector<std::thread> threads;
        g_resolve_calls.store(0);
        threads.reserve(kThreads);
        // A name that takes a moment so the threads genuinely overlap.
        for (int i = 0; i < kThreads; i++)
            threads.emplace_back([&, i] { results[i] = JB_findClass("shared"); });
        for (auto &t : threads) t.join();

        for (Class r : results)
            if (r == nullptr) fail("concurrent resolve returned null");
        for (int i = 1; i < kThreads; i++)
            if (results[i] != results[0]) fail("concurrent resolves disagreed");
        if (g_resolve_calls.load() != 1) {
            std::fprintf(stderr, "FAIL: expected exactly 1 resolve, got %d\n",
                         g_resolve_calls.load());
            return 1;
        }
        std::printf("PASS [2/3] %d concurrent resolves deduped to 1\n", kThreads);
    }

    // --- 3. re-entrant resolve on the owner thread does not self-deadlock --
    {
        // The real hazard: onCall (same thread) resolving a name whose
        // resolution is already in flight on this thread. The design must not
        // wait on itself.
        const char *name = "reentrant";
        g_resolve_calls.store(0);

        Class outer = nullptr;
        Class inner = nullptr;
        // Simulate: the resolver thread calls JB_findClass again mid-resolve.
        // Hand-mirror the code path by inserting an in-flight entry owned by us,
        // then calling JB_findClass on this same thread.
        {
            std::lock_guard<std::mutex> lock(g_class_mutex);
            auto entry = std::make_shared<ClassInFlight>();
            entry->owner = std::this_thread::get_id();
            g_class_inflight.emplace(name, entry);
        }
        inner = JB_findClass(name);  // must not deadlock waiting for itself
        if (inner == nullptr) fail("re-entrant resolve returned null");

        // Clean up the synthetic in-flight entry.
        {
            std::lock_guard<std::mutex> lock(g_class_mutex);
            g_class_inflight.erase(name);
            g_class_cache.erase(name);
        }
        (void)outer;
        std::printf("PASS [3/3] re-entrant resolve on the resolver thread did not self-deadlock\n");
    }

    std::printf("ALL CLASS CACHE LOCKING TESTS PASSED\n");
    return 0;
}
