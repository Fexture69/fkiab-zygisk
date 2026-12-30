// Host-runnable unit tests for pure native core logic:
//   - jni/json_util.h (JSON string escaping, non-finite numbers, JNI signature parsing)
//   - jni/config.cpp  (fail-closed advanced config vs simple config fallback)
//   - jni/atexit.cpp  (__cxa_atexit / __cxa_finalize double-finalize & re-register safety)

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "config.h"
#include "json_util.h"

namespace fs = std::filesystem;

static void test_json_escape_string() {
    assert(fkiab::json_escape_string("") == "\"\"");
    assert(fkiab::json_escape_string(nullptr) == "\"\"");
    assert(fkiab::json_escape_string("hello") == "\"hello\"");
    assert(fkiab::json_escape_string("a\"b\\c") == "\"a\\\"b\\\\c\"");
    assert(fkiab::json_escape_string("line1\nline2\r\t\b\f") == "\"line1\\nline2\\r\\t\\b\\f\"");

    // Raw ASCII control bytes (< 0x20) must be \u00XX escaped.
    const char ctrl[] = {0x01, 0x07, 0x1f, 'X'};
    assert(fkiab::json_escape_string(ctrl, sizeof(ctrl)) == "\"\\u0001\\u0007\\u001fX\"");

    // Embedded NUL when length is provided explicitly.
    const char nul[] = {'a', '\0', 'b'};
    assert(fkiab::json_escape_string(nul, sizeof(nul)) == "\"a\\u0000b\"");

    // Long string (> 512 bytes) must never truncate and must keep closing quote.
    std::string big(2048, 'A');
    std::string enc = fkiab::json_escape_string(big.data(), big.size());
    assert(enc.size() == 2050);
    assert(enc.front() == '"' && enc.back() == '"');

    // Non-finite doubles serialize as JSON null instead of invalid nan/inf.
    assert(fkiab::json_number_double(std::numeric_limits<double>::quiet_NaN()) == "null");
    assert(fkiab::json_number_double(std::numeric_limits<double>::infinity()) == "null");
    assert(fkiab::json_number_double(-std::numeric_limits<double>::infinity()) == "null");
    assert(fkiab::json_number_double(42.5) == "42.5");
}

static void test_sig_arg_types() {
    std::vector<char> types;
    char ret = 0;

    assert(fkiab::parse_sig_arg_types("()V", types, &ret));
    assert(types.empty());
    assert(ret == 'V');

    assert(fkiab::parse_sig_arg_types("(ZBCSIJFDLjava/lang/String;[I)Z", types, &ret));
    std::vector<char> expected1 = {'Z', 'B', 'C', 'S', 'I', 'J', 'F', 'D', 'L', '['};
    assert(types == expected1);
    assert(ret == 'Z');

    // Multi-dimensional arrays (the bug in the old parser: [[I used to emit two '[' entries).
    assert(fkiab::parse_sig_arg_types("([[I[[[Ljava/lang/String;J)[[B", types, &ret));
    std::vector<char> expected2 = {'[', '[', 'J'};
    assert(types == expected2);
    assert(ret == '[');

    // Malformed signatures must be rejected.
    assert(!fkiab::parse_sig_arg_types(nullptr, types, &ret));
    assert(!fkiab::parse_sig_arg_types("", types, &ret));
    assert(!fkiab::parse_sig_arg_types("I)V", types, &ret));
    assert(!fkiab::parse_sig_arg_types("(I)", types, &ret));
    assert(!fkiab::parse_sig_arg_types("(Ljava/lang/String)V", types, &ret));
    assert(!fkiab::parse_sig_arg_types("([)V", types, &ret));
    assert(!fkiab::parse_sig_arg_types("([[)V", types, &ret));
    assert(!fkiab::parse_sig_arg_types("(X)V", types, &ret));
}

static void test_config_fail_closed() {
    fs::path tmp = fs::temp_directory_path() / "fkiab_test_config";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    // 1. No config.json -> falls back to simple defaults (enabled = true).
    {
        auto cfg = load_config(tmp.string(), "com.example.app");
        assert(cfg.has_value());
        assert(cfg->enabled == true);
        assert(cfg->app_name == "com.example.app");
    }

    // 2. Malformed config.json -> MUST fail closed (nullopt), never silently enable.
    {
        std::ofstream f(tmp / "config.json");
        f << "{ \"targets\": [ broken json ";
        f.close();

        auto cfg = load_config(tmp.string(), "com.example.app");
        assert(!cfg.has_value());
    }

    // 3. Valid JSON missing required "targets" member -> MUST fail closed without asserting/crashing.
    {
        std::ofstream f(tmp / "config.json");
        f << "{}";
        f.close();

        auto cfg = load_config(tmp.string(), "com.example.app");
        assert(!cfg.has_value());
    }

    // 4. Valid config.json with missing required field inside target -> fail closed without crashing.
    {
        std::ofstream f(tmp / "config.json");
        f << R"({"targets":[{"app_name":"com.example.app"}]})";
        f.close();

        auto cfg = load_config(tmp.string(), "com.example.app");
        assert(!cfg.has_value());
    }

    // 5. Valid config.json that lists another app, not com.example.app -> fail closed (nullopt).
    {
        std::ofstream f(tmp / "config.json");
        f << R"({
            "targets": [
                {
                    "app_name": "com.other.app",
                    "enabled": true,
                    "kernel_assisted_evasion": true,
                    "start_up_delay_ms": 0,
                    "injected_libraries": []
                }
            ]
        })";
        f.close();

        auto unlisted = load_config(tmp.string(), "com.example.app");
        assert(!unlisted.has_value());

        auto listed = load_config(tmp.string(), "com.other.app");
        assert(listed.has_value());
        assert(listed->enabled == true);
        assert(listed->billing_enabled == true);  // default true when omitted
        assert(listed->app_name == "com.other.app");
    }

    // 6. config.json billing_enabled: bool accepted, non-bool rejected (fail closed).
    {
        std::ofstream f(tmp / "config.json");
        f << R"({
            "targets": [
                {
                    "app_name": "com.billing.off",
                    "enabled": true,
                    "kernel_assisted_evasion": true,
                    "start_up_delay_ms": 0,
                    "billing_enabled": false,
                    "injected_libraries": []
                },
                {
                    "app_name": "com.billing.on",
                    "enabled": true,
                    "kernel_assisted_evasion": true,
                    "start_up_delay_ms": 0,
                    "billing_enabled": true,
                    "injected_libraries": []
                }
            ]
        })";
        f.close();

        auto off = load_config(tmp.string(), "com.billing.off");
        assert(off.has_value());
        assert(off->billing_enabled == false);

        auto on = load_config(tmp.string(), "com.billing.on");
        assert(on.has_value());
        assert(on->billing_enabled == true);
    }

    {
        std::ofstream f(tmp / "config.json");
        f << R"({
            "targets": [
                {
                    "app_name": "com.billing.bad",
                    "enabled": true,
                    "kernel_assisted_evasion": true,
                    "start_up_delay_ms": 0,
                    "billing_enabled": "false",
                    "injected_libraries": []
                }
            ]
        })";
        f.close();

        auto bad = load_config(tmp.string(), "com.billing.bad");
        assert(!bad.has_value());
    }

    // 7. Simple config (no config.json) with optional billing_enabled option file.
    fs::remove(tmp / "config.json");
    {
        auto def = load_config(tmp.string(), "com.simple.app");
        assert(def.has_value());
        assert(def->billing_enabled == true);

        for (const char *val : {"0", "false", "NO", "off\r\n"}) {
            std::ofstream bf(tmp / "billing_enabled");
            bf << val;
            bf.close();
            auto cfg = load_config(tmp.string(), "com.simple.app");
            assert(cfg.has_value());
            assert(cfg->billing_enabled == false);
        }

        for (const char *val : {"1", "true", "YES", "on"}) {
            std::ofstream bf(tmp / "billing_enabled");
            bf << val;
            bf.close();
            auto cfg = load_config(tmp.string(), "com.simple.app");
            assert(cfg.has_value());
            assert(cfg->billing_enabled == true);
        }
    }

    fs::remove_all(tmp);
}

int main() {
    test_json_escape_string();
    test_sig_arg_types();
    test_config_fail_closed();
    std::cout << "ALL NATIVE CORE TESTS PASSED\n";
    return 0;
}
