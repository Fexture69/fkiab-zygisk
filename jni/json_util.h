#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace fkiab {

// Encode a UTF-8 byte sequence as a valid RFC 8259 JSON string literal
// (including surrounding quotes) with full escaping for quotes, backslashes,
// and all ASCII control characters (< 0x20). Arbitrary length; never truncates.
inline std::string json_escape_string(const char *s, size_t len) {
    std::string out;
    out.reserve(len + 2);
    out.push_back('"');
    if (s) {
        for (size_t i = 0; i < len; i++) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            switch (c) {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b";  break;
                case '\f': out += "\\f";  break;
                case '\n': out += "\\n";  break;
                case '\r': out += "\\r";  break;
                case '\t': out += "\\t";  break;
                default:
                    if (c < 0x20) {
                        char hex[7];
                        std::snprintf(hex, sizeof(hex), "\\u%04x", (unsigned int)c);
                        out += hex;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
    }
    out.push_back('"');
    return out;
}

inline std::string json_escape_string(const char *s) {
    return json_escape_string(s, s ? std::strlen(s) : 0);
}

inline std::string json_number_double(double d) {
    if (!std::isfinite(d)) return "null";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", d);
    return std::string(buf);
}

// Parse a JNI method signature "(...)R" and extract the per-parameter JNI type
// character ('Z','B','C','S','I','J','F','D','L','['). Handles arbitrary
// multi-dimensional arrays such as "[[I" and "[[[Ljava/lang/String;".
// Returns false if the signature is syntactically malformed.
inline bool parse_sig_arg_types(const char *sig, std::vector<char> &out, char *ret_type = nullptr) {
    out.clear();
    if (!sig || sig[0] != '(') return false;
    const char *p = sig + 1;
    while (*p && *p != ')') {
        switch (*p) {
            case 'Z': case 'B': case 'C': case 'S':
            case 'I': case 'J': case 'F': case 'D':
                out.push_back(*p);
                p++;
                break;
            case 'L':
                out.push_back('L');
                p++;
                while (*p && *p != ';') p++;
                if (*p != ';') return false;
                p++;
                break;
            case '[':
                out.push_back('[');
                while (*p == '[') p++;
                if (*p == 'L') {
                    p++;
                    while (*p && *p != ';') p++;
                    if (*p != ';') return false;
                    p++;
                } else if (*p == 'Z' || *p == 'B' || *p == 'C' || *p == 'S' ||
                           *p == 'I' || *p == 'J' || *p == 'F' || *p == 'D') {
                    p++;
                } else {
                    return false;
                }
                break;
            default:
                return false;
        }
    }
    if (*p != ')') return false;
    p++;
    if (*p == '\0') return false;
    if (ret_type) *ret_type = *p;
    return true;
}

}  // namespace fkiab
