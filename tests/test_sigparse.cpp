// Host test for the signature walker that jni/java_bridge.cpp's SigParser now
// delegates to. Run from the repo root:
//   g++ -std=c++20 -Ijni tests/test_sigparse.cpp -o /tmp/sigparse && /tmp/sigparse
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "json_util.h"

static std::string join(const std::vector<char> &v) {
    std::string s;
    for (char c : v) {
        s += c;
        s += ',';
    }
    return s;
}

int main() {
    std::vector<char> t;
    char rt = 0;

    // Valid shapes the varargs callers (JB_call*, JB_newObject) depend on.
    assert(fkiab::parse_sig_arg_types("()V", t, &rt));
    assert(t.empty() && rt == 'V');

    assert(fkiab::parse_sig_arg_types("(I)V", t, &rt));
    assert(t.size() == 1 && t[0] == 'I' && rt == 'V');

    assert(fkiab::parse_sig_arg_types("(Ljava/lang/String;I)Z", t, &rt));
    assert(t.size() == 2 && t[0] == 'L' && t[1] == 'I' && rt == 'Z');

    assert(fkiab::parse_sig_arg_types("([[I[[[Ljava/lang/String;J)V", t, &rt));
    assert(t.size() == 3 && t[0] == '[' && t[1] == '[' && t[2] == 'J' && rt == 'V');

    assert(fkiab::parse_sig_arg_types("([B)V", t, &rt));
    assert(t.size() == 1 && t[0] == '[');

    assert(fkiab::parse_sig_arg_types("(JLjava/lang/Object;[D)D", t, &rt));
    assert(t.size() == 3 && t[0] == 'J' && t[1] == 'L' && t[2] == '[' && rt == 'D');

    // Malformed shapes must be REJECTED. These are the inputs that used to
    // walk past the terminating NUL (p++ then *p) or never terminate.
    assert(!fkiab::parse_sig_arg_types("(I", t, &rt));
    assert(!fkiab::parse_sig_arg_types("(Ljava/lang/String", t, &rt));
    assert(!fkiab::parse_sig_arg_types("([", t, &rt));
    assert(!fkiab::parse_sig_arg_types("(", t, &rt));
    assert(!fkiab::parse_sig_arg_types("", t, &rt));
    assert(!fkiab::parse_sig_arg_types(nullptr, t, &rt));
    assert(!fkiab::parse_sig_arg_types("(I)", t, &rt));      // no return type
    assert(!fkiab::parse_sig_arg_types("([[[", t, &rt));     // arrays then EOF
    assert(!fkiab::parse_sig_arg_types("I)V", t, &rt));      // no opening paren
    assert(!fkiab::parse_sig_arg_types("(V)V", t, &rt));     // void parameter

    // A record of the parsed types is left in `t` on failure paths only up to
    // the point of failure; the caller must not use it when we return false.
    std::printf("parse_sig_arg_types: all asserts passed\n");
    return 0;
}
