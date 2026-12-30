#include "sysapp.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "log.h"

// Android Binary XML (ABX) reader for /data/system/packages.xml.
// Format (AOSP BinaryXmlSerializer/FastDataOutput, corroborated by
// abx-functions.hpp / abx-go / CCL writeup):
//   magic: 'A' 'B' 'X' 0x00
//   stream of tokens: 1 byte = (type << 4) | event, then payload per type:
//     event 15 (ATTRIBUTE): interned attr name, then typed value
//     events 2/3 (START/END_TAG): typed tag name
//     other events: typed data (or nothing for TYPE_NULL / type 0)
//   string payloads: u16 big-endian length + UTF-8 bytes
//   TYPE_STRING_INTERNED: u16 id; 0xFFFF = new: u16 len + UTF-8, pool.push_back
//   INT/INT_HEX: 4 bytes, LONG/LONG_HEX: 8, FLOAT: 4, DOUBLE: 8 (big-endian)
//   BOOLEAN_TRUE/FALSE, TYPE_NULL, type 0: no payload
// We reconstruct plain text (raw, unescaped) and locate the package block.

namespace {

constexpr const char *kPkgsPath = "/data/system/packages.xml";

constexpr int EV_START_DOCUMENT = 0;
constexpr int EV_END_DOCUMENT = 1;
constexpr int EV_START_TAG = 2;
constexpr int EV_END_TAG = 3;
constexpr int EV_ATTRIBUTE = 15;

constexpr int TY_NULL = 0x10;
constexpr int TY_STRING = 0x20;
constexpr int TY_STRING_INTERNED = 0x30;
constexpr int TY_BYTES_HEX = 0x40;
constexpr int TY_BYTES_BASE64 = 0x50;
constexpr int TY_INT = 0x60;
constexpr int TY_INT_HEX = 0x70;
constexpr int TY_LONG = 0x80;
constexpr int TY_LONG_HEX = 0x90;
constexpr int TY_FLOAT = 0xA0;
constexpr int TY_DOUBLE = 0xB0;
constexpr int TY_BOOLEAN_TRUE = 0xC0;
constexpr int TY_BOOLEAN_FALSE = 0xD0;

struct Reader {
    const char *p;
    size_t n;
    size_t i = 0;
    bool err = false;

    bool need(size_t k) {
        if (k > n - i) { err = true; return false; }
        return true;
    }
    unsigned u8() { return need(1) ? (unsigned char)p[i++] : 0; }
    uint32_t be16() {
        if (!need(2)) return 0;
        uint32_t v = ((unsigned char)p[i] << 8) | (unsigned char)p[i + 1];
        i += 2;
        return v;
    }
    uint32_t be32() {
        if (!need(4)) return 0;
        uint32_t v = ((uint32_t)(unsigned char)p[i] << 24) |
                     ((uint32_t)(unsigned char)p[i + 1] << 16) |
                     ((uint32_t)(unsigned char)p[i + 2] << 8) |
                     (uint32_t)(unsigned char)p[i + 3];
        i += 4;
        return v;
    }

    std::string read_data(int ty, std::vector<std::string> &pool) {
        switch (ty) {
            case 0:
            case TY_NULL:
            case TY_BOOLEAN_TRUE:
            case TY_BOOLEAN_FALSE:
                return {};
            case TY_STRING: {
                uint32_t len = be16();
                if (!need(len)) return {};
                std::string s(p + i, len);
                i += len;
                return s;
            }
            case TY_STRING_INTERNED: {
                uint32_t id = be16();
                if (id == 0xFFFF) {
                    uint32_t len = be16();
                    if (!need(len)) return {};
                    std::string s(p + i, len);
                    i += len;
                    pool.push_back(s);
                    return s;
                }
                if (id < pool.size()) return pool[id];
                err = true;
                return {};
            }
            case TY_INT:
            case TY_INT_HEX:
                be32();
                return {};
            case TY_LONG:
            case TY_LONG_HEX:
                be32();
                be32();
                return {};
            case TY_FLOAT:
                be32();
                return {};
            case TY_DOUBLE:
                be32();
                be32();
                return {};
            case TY_BYTES_HEX:
            case TY_BYTES_BASE64: {
                uint32_t len = be16();
                if (!need(len)) return {};
                i += len;
                return {};
            }
            default:
                err = true;
                return {};
        }
    }
};

bool path_is_system(const std::string &cp) {
    static const char *kSystem[] = {"/system/", "/system_ext/", "/product/",
                                    "/vendor/",  "/odm/",       "/apex/"};
    for (const char *pre : kSystem) {
        if (cp.compare(0, strlen(pre), pre) == 0) return true;
    }
    return false;  // includes /data/app/... (user) and anything else
}

}  // namespace

bool decode_abx(const char *buf, size_t sz, std::string &out) {
    out.clear();
    if (!buf || sz < 4 || memcmp(buf, "ABX\0", 4) != 0) return false;
    Reader r{buf, sz};
    r.i = 4;
    std::vector<std::string> pool;
    pool.reserve(512);
    std::vector<std::string> tag_stack;
    bool tag_open = false;
    out.reserve(sz * 2);

    while (r.i < r.n && !r.err) {
        unsigned b = r.u8();
        int ev = b & 0x0F;
        int ty = b & 0xF0;
        if (ev == EV_ATTRIBUTE) {
            // attribute name is always interned, value typed per ty
            std::string name = r.read_data(TY_STRING_INTERNED, pool);
            std::string val = r.read_data(ty, pool);
            if (r.err) break;
            out += ' ';
            out += name;
            out += "=\"";
            out += val;
            out += '"';
        } else if (ev == EV_START_TAG) {
            std::string nm = r.read_data(ty, pool);
            if (r.err) break;
            if (tag_open) { out += '>'; tag_open = false; }
            out += '<';
            out += nm;
            tag_stack.push_back(nm);
            tag_open = true;
        } else if (ev == EV_END_TAG) {
            std::string nm = r.read_data(ty, pool);
            if (r.err) break;
            if (tag_open) { out += '>'; tag_open = false; }
            out += "</";
            out += nm;
            out += '>';
            if (!tag_stack.empty()) tag_stack.pop_back();
        } else {
            std::string data = r.read_data(ty, pool);
            if (r.err) break;
            (void)ev;
            (void)data;
            if (ev == EV_START_DOCUMENT || ev == EV_END_DOCUMENT) continue;
            if (tag_open) { out += '>'; tag_open = false; }
            out += data;
        }
    }
    return !r.err;
}

bool is_system_package_from_data(const char *buf, size_t sz, const std::string &pkg) {
    if (pkg.empty()) {
        LOGW("syscheck: empty package name -- fail-closed (system)");
        return true;
    }
    if (!buf && sz > 0) {
        LOGW("syscheck: null buffer -- fail-closed (system)");
        return true;
    }

    std::string xml;
    if (!decode_abx(buf, sz, xml)) {
        // Android <= 8.1 stores plain-text packages.xml; ABX only exists
        // from Android 9 on. Accept it when the first non-space char is '<'.
        size_t k = 0;
        while (k < sz && (buf[k] == ' ' || buf[k] == '\t' ||
                          buf[k] == '\r' || buf[k] == '\n'))
            k++;
        if (k < sz && buf[k] == '<') {
            xml.assign(buf, sz);
        } else {
            LOGW("syscheck: packages.xml decode failed -- fail-closed (system)");
            return true;
        }
    }

    // locate `<package ...> ... </package>` block containing name="pkg"
    const std::string name_attr = "name=\"" + pkg + "\"";
    size_t pos = 0;
    while ((pos = xml.find("<package ", pos)) != std::string::npos) {
        size_t end = xml.find("</package>", pos);
        if (end == std::string::npos) end = xml.size();
        size_t npos = xml.find(name_attr, pos);
        if (npos != std::string::npos && npos < end) {
            std::string cp;
            size_t a = xml.find("codePath=\"", pos);
            if (a != std::string::npos && a < end) {
                size_t q = xml.find('"', a + 10);
                if (q != std::string::npos && q < end) cp = xml.substr(a + 10, q - a - 10);
            }
            if (cp.empty()) {
                size_t c = xml.find("<codePath>", pos);
                if (c != std::string::npos && c < end) {
                    size_t e = xml.find("</codePath>", c);
                    if (e != std::string::npos && e < end) cp = xml.substr(c + 10, e - c - 10);
                }
            }
            if (cp.empty()) {
                LOGW("syscheck: %s found but no codePath -- fail-closed (system)",
                     pkg.c_str());
                return true;
            }
            bool sys = path_is_system(cp);
            LOGI("syscheck: %s codePath=%s -> %s", pkg.c_str(), cp.c_str(),
                 sys ? "SYSTEM (blocked)" : "user (allowed)");
            return sys;
        }
        pos = end;
    }
    LOGW("syscheck: %s not found in packages.xml -- fail-closed (system)",
         pkg.c_str());
    return true;
}

bool is_system_package(const std::string &pkg) {
    FILE *f = fopen(kPkgsPath, "rb");
    if (!f) {
        LOGW("syscheck: cannot read %s (%s) -- fail-closed (system)", kPkgsPath,
             strerror(errno));
        return true;
    }
    std::string buf;
    char tmp[16384];
    size_t got;
    while ((got = fread(tmp, 1, sizeof(tmp), f)) > 0) buf.append(tmp, got);
    fclose(f);

    return is_system_package_from_data(buf.data(), buf.size(), pkg);
}
