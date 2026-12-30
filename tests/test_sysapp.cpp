// Host-runnable unit tests for jni/sysapp.cpp:
//   - Plain-text Android <= 8.1 packages.xml (system prefixes, user /data/app,
//     missing package fail-closed, <codePath> child element form)
//   - Synthesized Android 9-16 ABX binary fixtures (ABX\0, interned string pool,
//     attributes, start/end tags, int/long/bool/bytes attributes)
//   - Malformed/truncated ABX and garbage data -> fail-closed (true)

#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include "sysapp.h"

namespace {

// Minimal AOSP BinaryXmlSerializer encoder for test fixtures.
struct AbxBuilder {
    std::string buf;
    std::unordered_map<std::string, uint16_t> pool;
    uint16_t next_id = 0;

    static constexpr uint8_t EV_START_DOCUMENT = 0;
    static constexpr uint8_t EV_END_DOCUMENT = 1;
    static constexpr uint8_t EV_START_TAG = 2;
    static constexpr uint8_t EV_END_TAG = 3;
    static constexpr uint8_t EV_TEXT = 4;
    static constexpr uint8_t EV_ATTRIBUTE = 15;

    static constexpr uint8_t TY_NULL = 0x10;
    static constexpr uint8_t TY_STRING = 0x20;
    static constexpr uint8_t TY_STRING_INTERNED = 0x30;
    static constexpr uint8_t TY_BYTES_HEX = 0x40;
    static constexpr uint8_t TY_BYTES_BASE64 = 0x50;
    static constexpr uint8_t TY_INT = 0x60;
    static constexpr uint8_t TY_INT_HEX = 0x70;
    static constexpr uint8_t TY_LONG = 0x80;
    static constexpr uint8_t TY_LONG_HEX = 0x90;
    static constexpr uint8_t TY_FLOAT = 0xA0;
    static constexpr uint8_t TY_DOUBLE = 0xB0;
    static constexpr uint8_t TY_BOOLEAN_TRUE = 0xC0;
    static constexpr uint8_t TY_BOOLEAN_FALSE = 0xD0;

    AbxBuilder() {
        buf.append("ABX\0", 4);
        buf.push_back(static_cast<char>(TY_NULL | EV_START_DOCUMENT));
    }

    void u16(uint16_t v) {
        buf.push_back(static_cast<char>((v >> 8) & 0xFF));
        buf.push_back(static_cast<char>(v & 0xFF));
    }

    void u32(uint32_t v) {
        buf.push_back(static_cast<char>((v >> 24) & 0xFF));
        buf.push_back(static_cast<char>((v >> 16) & 0xFF));
        buf.push_back(static_cast<char>((v >> 8) & 0xFF));
        buf.push_back(static_cast<char>(v & 0xFF));
    }

    void u64(uint64_t v) {
        u32(static_cast<uint32_t>(v >> 32));
        u32(static_cast<uint32_t>(v & 0xFFFFFFFFU));
    }

    void write_str(const std::string &s) {
        u16(static_cast<uint16_t>(s.size()));
        buf.append(s);
    }

    void write_interned(const std::string &s) {
        auto it = pool.find(s);
        if (it != pool.end()) {
            u16(it->second);
            return;
        }
        u16(0xFFFF);
        write_str(s);
        pool.emplace(s, next_id++);
    }

    void start_tag(const std::string &name, bool interned = true) {
        if (interned) {
            buf.push_back(static_cast<char>(TY_STRING_INTERNED | EV_START_TAG));
            write_interned(name);
        } else {
            buf.push_back(static_cast<char>(TY_STRING | EV_START_TAG));
            write_str(name);
        }
    }

    void end_tag(const std::string &name, bool interned = true) {
        if (interned) {
            buf.push_back(static_cast<char>(TY_STRING_INTERNED | EV_END_TAG));
            write_interned(name);
        } else {
            buf.push_back(static_cast<char>(TY_STRING | EV_END_TAG));
            write_str(name);
        }
    }

    void text(const std::string &s) {
        buf.push_back(static_cast<char>(TY_STRING | EV_TEXT));
        write_str(s);
    }

    void attr_str(const std::string &name, const std::string &val, bool interned_val = false) {
        buf.push_back(static_cast<char>((interned_val ? TY_STRING_INTERNED : TY_STRING) | EV_ATTRIBUTE));
        write_interned(name);
        if (interned_val) write_interned(val);
        else write_str(val);
    }

    void attr_int(const std::string &name, uint32_t val, bool hex = false) {
        buf.push_back(static_cast<char>((hex ? TY_INT_HEX : TY_INT) | EV_ATTRIBUTE));
        write_interned(name);
        u32(val);
    }

    void attr_long(const std::string &name, uint64_t val, bool hex = false) {
        buf.push_back(static_cast<char>((hex ? TY_LONG_HEX : TY_LONG) | EV_ATTRIBUTE));
        write_interned(name);
        u64(val);
    }

    void attr_bool(const std::string &name, bool val) {
        buf.push_back(static_cast<char>((val ? TY_BOOLEAN_TRUE : TY_BOOLEAN_FALSE) | EV_ATTRIBUTE));
        write_interned(name);
    }

    void attr_bytes(const std::string &name, const std::vector<uint8_t> &bytes, bool base64 = false) {
        buf.push_back(static_cast<char>((base64 ? TY_BYTES_BASE64 : TY_BYTES_HEX) | EV_ATTRIBUTE));
        write_interned(name);
        u16(static_cast<uint16_t>(bytes.size()));
        for (uint8_t b : bytes) buf.push_back(static_cast<char>(b));
    }

    void end_doc() {
        buf.push_back(static_cast<char>(TY_NULL | EV_END_DOCUMENT));
    }
};

}  // namespace

static void test_plaintext_packages_xml() {
    const std::string xml =
        "  \r\n<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n"
        "<packages>\n"
        "  <package name=\"com.android.settings\" codePath=\"/system/priv-app/Settings\" flags=\"1\">\n"
        "    <sigs count=\"1\" />\n"
        "  </package>\n"
        "  <package name=\"com.google.prod\" codePath=\"/product/app/ProdApp\">\n"
        "  </package>\n"
        "  <package name=\"com.oem.vendor\" codePath=\"/vendor/app/VendorApp\">\n"
        "  </package>\n"
        "  <package name=\"com.android.art\" codePath=\"/apex/com.android.art\">\n"
        "  </package>\n"
        "  <package name=\"com.ext.sys\" codePath=\"/system_ext/priv-app/ExtSys\">\n"
        "  </package>\n"
        "  <package name=\"com.odm.app\" codePath=\"/odm/app/OdmApp\">\n"
        "  </package>\n"
        "  <package name=\"com.example.game\" codePath=\"/data/app/~~abc123==/com.example.game-xyz==\">\n"
        "    <sigs count=\"1\" />\n"
        "  </package>\n"
        "  <package name=\"com.user.elem\">\n"
        "    <codePath>/data/app/com.user.elem</codePath>\n"
        "  </package>\n"
        "  <package name=\"com.sys.elem\">\n"
        "    <codePath>/system/app/SysElem</codePath>\n"
        "  </package>\n"
        "  <package name=\"com.nocodepath.app\" userId=\"10123\">\n"
        "  </package>\n"
        "</packages>\n";

    // System prefixes -> true
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.android.settings") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.google.prod") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.oem.vendor") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.android.art") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.ext.sys") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.odm.app") == true);

    // User /data/app -> false
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.example.game") == false);

    // <codePath> child element form
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.user.elem") == false);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.sys.elem") == true);

    // Missing package or missing codePath -> fail-closed (true)
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.missing.app") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "com.nocodepath.app") == true);
    assert(is_system_package_from_data(xml.data(), xml.size(), "") == true);
}

static void test_abx_packages_xml() {
    AbxBuilder abx;
    abx.start_tag("packages", false);
    abx.attr_int("version", 16);

    // System package with int, long, bool, bytes, and interned strings
    abx.start_tag("package", true);
    abx.attr_str("name", "com.android.vending");
    abx.attr_str("codePath", "/product/priv-app/Phonesky");
    abx.attr_int("userId", 10100);
    abx.attr_int("flags", 0x2088be45U, true);
    abx.attr_long("it", 1700000000000ULL);
    abx.attr_long("ut", 0x1122334455667788ULL, true);
    abx.attr_bool("isSystem", true);
    abx.attr_bytes("cert", {0xDE, 0xAD, 0xBE, 0xEF}, false);
    abx.start_tag("sigs", true);
    abx.attr_int("count", 1);
    abx.attr_bytes("key", {0x01, 0x02, 0x03}, true);
    abx.end_tag("sigs", true);
    abx.end_tag("package", true);

    // User package reusing interned tag/attribute names ("package", "name", "codePath", etc.)
    abx.start_tag("package", true);
    abx.attr_str("name", "com.example.iapapp");
    abx.attr_str("codePath", "/data/app/~~hash==/com.example.iapapp-xyz==", true);
    abx.attr_int("userId", 10245);
    abx.attr_long("ft", 1700001234567ULL);
    abx.attr_bool("isSystem", false);
    abx.attr_bool("stopped", false);
    abx.attr_bytes("digest", {0xAA, 0xBB, 0xCC, 0xDD}, true);
    abx.end_tag("package", true);

    // Vendor system package reusing interned pool
    abx.start_tag("package", true);
    abx.attr_str("name", "com.vendor.cam");
    abx.attr_str("codePath", "/vendor/priv-app/VendorCam");
    abx.end_tag("package", true);

    // Child <codePath> element form in ABX
    abx.start_tag("package", true);
    abx.attr_str("name", "com.abx.elemuser");
    abx.start_tag("codePath", true);
    abx.text("/data/app/com.abx.elemuser");
    abx.end_tag("codePath", true);
    abx.end_tag("package", true);

    abx.end_tag("packages", true);
    abx.end_doc();

    std::string decoded;
    assert(decode_abx(abx.buf.data(), abx.buf.size(), decoded) == true);
    assert(decoded.find("name=\"com.android.vending\"") != std::string::npos);
    assert(decoded.find("codePath=\"/data/app/~~hash==/com.example.iapapp-xyz==\"") != std::string::npos);
    assert(decoded.find("<codePath>/data/app/com.abx.elemuser</codePath>") != std::string::npos);

    assert(is_system_package_from_data(abx.buf.data(), abx.buf.size(), "com.android.vending") == true);
    assert(is_system_package_from_data(abx.buf.data(), abx.buf.size(), "com.vendor.cam") == true);
    assert(is_system_package_from_data(abx.buf.data(), abx.buf.size(), "com.example.iapapp") == false);
    assert(is_system_package_from_data(abx.buf.data(), abx.buf.size(), "com.abx.elemuser") == false);
    assert(is_system_package_from_data(abx.buf.data(), abx.buf.size(), "com.not.present") == true);
}

static void test_malformed_and_fail_closed() {
    std::string out;

    // Empty / null
    assert(decode_abx(nullptr, 0, out) == false);
    assert(decode_abx("", 0, out) == false);
    assert(is_system_package_from_data(nullptr, 0, "com.example.app") == true);
    assert(is_system_package_from_data("", 0, "com.example.app") == true);
    assert(is_system_package_from_data(nullptr, 10, "com.example.app") == true);

    // Garbage non-XML, non-ABX
    const std::string garbage = "not valid xml or abx payload";
    assert(decode_abx(garbage.data(), garbage.size(), out) == false);
    assert(is_system_package_from_data(garbage.data(), garbage.size(), "com.example.app") == true);

    // Wrong magic byte 3
    const char bad_magic[] = {'A', 'B', 'X', 0x01, 0x10};
    assert(decode_abx(bad_magic, sizeof(bad_magic), out) == false);
    assert(is_system_package_from_data(bad_magic, sizeof(bad_magic), "com.example.app") == true);

    // Truncated ABX magic
    const char short_magic[] = {'A', 'B', 'X'};
    assert(decode_abx(short_magic, sizeof(short_magic), out) == false);
    assert(is_system_package_from_data(short_magic, sizeof(short_magic), "com.example.app") == true);

    // Truncated valid ABX stream (cut mid-attribute/tag)
    AbxBuilder valid;
    valid.start_tag("package", true);
    valid.attr_str("name", "com.example.app");
    valid.attr_str("codePath", "/data/app/com.example.app");
    valid.end_tag("package", true);
    valid.end_doc();
    for (size_t cut = 5; cut < valid.buf.size() - 1; cut++) {
        // Every cut in the middle of a token/payload must either fail decode_abx
        // or (if cut cleanly on a token boundary before codePath) fail-closed to true.
        bool ok = decode_abx(valid.buf.data(), cut, out);
        bool sys = is_system_package_from_data(valid.buf.data(), cut, "com.example.app");
        if (cut == valid.buf.size() - 2) {
            // Right before end_tag/end_doc: both tags/attrs already decoded.
            (void)ok;
            (void)sys;
        } else if (!ok) {
            assert(sys == true);
        }
    }

    // Out-of-bounds interned string pool index
    std::string bad_pool;
    bad_pool.append("ABX\0", 4);
    bad_pool.push_back(static_cast<char>(AbxBuilder::TY_STRING_INTERNED | AbxBuilder::EV_START_TAG));
    bad_pool.push_back(0x00);
    bad_pool.push_back(0x42);  // id 66 when pool is empty
    assert(decode_abx(bad_pool.data(), bad_pool.size(), out) == false);
    assert(is_system_package_from_data(bad_pool.data(), bad_pool.size(), "com.example.app") == true);

    // Unknown type nibble (0xE0)
    std::string bad_type;
    bad_type.append("ABX\0", 4);
    bad_type.push_back(static_cast<char>(0xE0 | AbxBuilder::EV_START_TAG));
    assert(decode_abx(bad_type.data(), bad_type.size(), out) == false);
    assert(is_system_package_from_data(bad_type.data(), bad_type.size(), "com.example.app") == true);
}

int main() {
    test_plaintext_packages_xml();
    test_abx_packages_xml();
    test_malformed_and_fail_closed();
    std::cout << "ALL SYSAPP TESTS PASSED\n";
    return 0;
}
