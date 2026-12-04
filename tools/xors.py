#!/usr/bin/env python3
# xors.py - emit obfuscated string functions in the project's XOR style.
#
#   python tools/xors.py java com.fkiab.zygisk= companion_pkg fg.ff= fake_billing
#   python tools/xors.py kotlin Fkiab-Zygisk= fkiab_zygisk 'Scripts (scope)'= scripts_scope
#
# A "NAME= NAME" pair means the function name is also the string.
# "NAME= TEXT" uses TEXT. Without "=", the bare word is both the string and the name.
#
# The style matches app/tools/strfunc.py and helper/src/qzx/hlp/Strings.java:
# one int array per string, each byte XOR a per-function key, assembled at runtime.

import sys


def emit_java(name, text):
    """helper/src/qzx/hlp/Strings.java style: dec(int[], key)."""
    key = 127 + (ord(text[0]) % 32)
    codes = [str(ord(ch) ^ key) for ch in text]
    lines = []
    for i in range(0, len(codes), 12):
        lines.append("            " + ", ".join(codes[i:i + 12]) + ",\n")
    return (
        f"    public static String {name}() {{\n"
        f"        return dec(new int[] {{\n" + "".join(lines) +
        f"        }}, {key});\n"
        f"    }}"
    )


def emit_kotlin(name, text):
    """app/src/main/java/com/fkiab/zygisk/str.kt style: local StringBuilder."""
    key = 127 + (ord(text[0]) % 32)
    arr = ", ".join(str(ord(ch) ^ key) for ch in text)
    return (
        f"fun {name}(): String {{\n"
        f"    val sb = StringBuilder()\n"
        f"    val arr = intArrayOf({arr})\n"
        f"    for (num in arr) {{\n"
        f"        sb.append((num.xor({key})).toChar())\n"
        f"    }}\n"
        f"    return sb.toString()\n"
        f"}}"
    )


def main(argv):
    if len(argv) < 3:
        print("usage: xors.py java|kotlin WORD [NAME= TEXT] ...")
        return 2
    mode = argv[1].lower()
    if mode not in ("java", "kotlin"):
        print(f"mode must be java or kotlin, got '{mode}'")
        return 2
    out = []
    for spec in argv[2:]:
        if "=" in spec:
            name, text = spec.split("=", 1)
            name, text = name.strip(), text.strip()
        else:
            name = text = spec
        out.append(emit_java(name, text) if mode == "java" else emit_kotlin(name, text))
        out.append("")
    print("\n".join(out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
