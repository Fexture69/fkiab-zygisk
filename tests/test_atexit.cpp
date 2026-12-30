// Unit test for jni/atexit.cpp: verifies LIFO callback order, double-finalize
// safety (no double-free), and re-registration after finalize (no UAF).

#include <cassert>
#include <iostream>
#include <vector>

extern "C" int test_cxa_atexit(void (*func)(void *), void *arg, void *dso);
extern "C" void test_cxa_finalize(void *dso);

static std::vector<int> g_order;

static void record_cb(void *arg) {
    g_order.push_back(static_cast<int>(reinterpret_cast<intptr_t>(arg)));
}

int main() {
    // Register more than initial capacity (8) to exercise realloc growth.
    for (int i = 1; i <= 12; i++) {
        assert(test_cxa_atexit(record_cb, reinterpret_cast<void *>(static_cast<intptr_t>(i)), nullptr) == 0);
    }

    // Finalize once: must run in reverse registration order (12..1).
    test_cxa_finalize(nullptr);
    assert(g_order.size() == 12);
    for (int i = 0; i < 12; i++) {
        assert(g_order[i] == 12 - i);
    }

    // Second finalize must be a safe no-op (previously double-freed g_array).
    g_order.clear();
    test_cxa_finalize(nullptr);
    assert(g_order.empty());

    // Re-registering after finalize must allocate cleanly (previously wrote through dangling pointer).
    assert(test_cxa_atexit(record_cb, reinterpret_cast<void *>(static_cast<intptr_t>(99)), nullptr) == 0);
    test_cxa_finalize(nullptr);
    assert(g_order.size() == 1 && g_order[0] == 99);

    std::cout << "ALL ATEXIT TESTS PASSED\n";
    return 0;
}
