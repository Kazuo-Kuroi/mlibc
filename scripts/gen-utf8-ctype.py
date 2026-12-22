#!/usr/bin/env python3
# Generate options/internal/generic/utf8-ctype-tables.cpp: the character
# classes and case maps of the built-in UTF-8 locale, from Unicode's
# UnicodeData.txt, in the three-level tables that glibc's locale files
# use and mlibc's charset code reads.
#
#   python3 scripts/gen-utf8-ctype.py UnicodeData.txt 18.0.0 > \
#       options/internal/generic/utf8-ctype-tables.cpp
#
# The second argument is the Unicode version, for the file's comment.
# Unicode's data is under the Unicode License v3 (LICENSE.unicode).
#
# The classes, as POSIX and glibc's C.UTF-8 have them:
#   upper   Lu            lower  Ll
#   alpha   L*, Nl, and Nd but for 0-9 (POSIX keeps digit to those)
#   digit   0-9           xdigit 0-9, A-F, a-f
#   space   \t\n\v\f\r, Zs but for the no-break spaces, U+2028, U+2029
#   blank   \t, Zs but for the no-break spaces
#   cntrl   Cc, U+2028, U+2029
#   print   every assigned character but Cc, Cs, U+2028 and U+2029
#   graph   print but Zs
#   punct   graph but alnum
#   alnum   alpha or digit
# toupper and tolower are the simple case mappings.

import sys

NOBREAK = {0x00A0, 0x2007, 0x202F}
SEPARATORS = {0x2028, 0x2029}
CLASSES = ["upper", "lower", "alpha", "digit", "xdigit", "space", "print",
           "graph", "blank", "cntrl", "punct", "alnum"]


def read(path):
    cats, upper, lower = {}, {}, {}
    first = None
    with open(path, encoding="ascii") as f:
        for line in f:
            field = line.rstrip("\n").split(";")
            cp, name, gc = int(field[0], 16), field[1], field[2]
            if name.endswith(", First>"):
                first = cp
                continue
            if name.endswith(", Last>"):
                for c in range(first, cp + 1):
                    cats[c] = gc
                first = None
                continue
            cats[cp] = gc
            if field[12]:
                upper[cp] = int(field[12], 16)
            if field[13]:
                lower[cp] = int(field[13], 16)
    return cats, upper, lower


def classify(cats):
    sets = {name: set() for name in CLASSES}
    for cp, gc in cats.items():
        ascii_digit = 0x30 <= cp <= 0x39
        if gc == "Lu":
            sets["upper"].add(cp)
        if gc == "Ll":
            sets["lower"].add(cp)
        if gc[0] == "L" or gc == "Nl" or (gc == "Nd" and not ascii_digit):
            sets["alpha"].add(cp)
        if ascii_digit:
            sets["digit"].add(cp)
        if ascii_digit or 0x41 <= cp <= 0x46 or 0x61 <= cp <= 0x66:
            sets["xdigit"].add(cp)
        if (0x09 <= cp <= 0x0D or cp == 0x20 or cp in SEPARATORS
                or (gc == "Zs" and cp not in NOBREAK)):
            sets["space"].add(cp)
        if cp == 0x09 or (gc == "Zs" and cp not in NOBREAK):
            sets["blank"].add(cp)
        if gc == "Cc" or cp in SEPARATORS:
            sets["cntrl"].add(cp)
        if gc not in ("Cc", "Cs") and cp not in SEPARATORS:
            sets["print"].add(cp)
    sets["graph"] = {cp for cp in sets["print"] if cats[cp] != "Zs"}
    sets["alnum"] = sets["alpha"] | sets["digit"]
    sets["punct"] = sets["graph"] - sets["alnum"]
    return sets


def check_ascii(sets):
    # The C locale's classes, which a UTF-8 locale keeps for ASCII.
    c = {
        "upper": lambda b: 0x41 <= b <= 0x5A,
        "lower": lambda b: 0x61 <= b <= 0x7A,
        "alpha": lambda b: 0x41 <= b <= 0x5A or 0x61 <= b <= 0x7A,
        "digit": lambda b: 0x30 <= b <= 0x39,
        "xdigit": lambda b: chr(b) in "0123456789ABCDEFabcdef",
        "space": lambda b: 0x09 <= b <= 0x0D or b == 0x20,
        "print": lambda b: 0x20 <= b <= 0x7E,
        "graph": lambda b: 0x21 <= b <= 0x7E,
        "blank": lambda b: b in (0x09, 0x20),
        "cntrl": lambda b: b < 0x20 or b == 0x7F,
        "punct": lambda b: 0x21 <= b <= 0x7E and not chr(b).isalnum(),
        "alnum": lambda b: chr(b).isalnum() and b < 0x80,
    }
    for name in CLASSES:
        for b in range(0x80):
            if (b in sets[name]) != c[name](b):
                sys.exit("%s differs from C for %#x" % (name, b))


def three_level(values, shift2, mask2, mask3, level3):
    """Build a table: header, level 1, then shared level 2 and 3 blocks.
    Offsets are in bytes from the table's start; 0 means all zero."""
    shift1, bound = 16, 0x110000 >> 16
    words = [shift1, bound, shift2, mask2, mask3] + [0] * bound
    blocks3, blocks2 = {}, {}

    def place(block, cache):
        if not any(block):
            return 0
        key = tuple(block)
        if key not in cache:
            cache[key] = len(words) * 4
            words.extend(block)
        return cache[key]

    for i1 in range(bound):
        block2 = []
        for i2 in range(mask2 + 1):
            base = (i1 << shift1) | (i2 << shift2)
            block2.append(place(level3(base), blocks3))
        words[5 + i1] = place(block2, blocks2)
    return words


def class_table(members):
    def level3(base):
        out = []
        for w in range(32):
            bits = 0
            for b in range(32):
                if base + w * 32 + b in members:
                    bits |= 1 << b
            out.append(bits)
        return out
    return three_level(members, 10, 63, 31, level3)


def map_table(mapping):
    def level3(base):
        return [(mapping.get(base + i, base + i) - (base + i)) & 0xFFFFFFFF
                for i in range(128)]
    return three_level(mapping, 7, 511, 127, level3)


def emit(name, words, out):
    out.write("frg::array<uint32_t, %d> %s = {\n" % (len(words), name))
    for i in range(0, len(words), 6):
        out.write("\t" + " ".join("0x%08x," % w for w in words[i:i + 6]) + "\n")
    out.write("};\n\n")


def main():
    cats, upper, lower = read(sys.argv[1])
    sets = classify(cats)
    check_ascii(sets)
    out = sys.stdout
    out.write("// Generated by scripts/gen-utf8-ctype.py from Unicode %s's "
              "UnicodeData.txt;\n// do not edit. The classes and case maps "
              "of the built-in UTF-8 locale.\n// Unicode's data is under the "
              "Unicode License v3: see LICENSE.unicode.\n\n" % sys.argv[2])
    out.write("#include <frg/array.hpp>\n#include <stdint.h>\n\n"
              "namespace mlibc {\n\n")
    for name in CLASSES:
        emit("utf8Class" + name.capitalize(), class_table(sets[name]), out)
    emit("utf8MapToUpper", map_table(upper), out)
    emit("utf8MapToLower", map_table(lower), out)
    out.write("} // namespace mlibc\n")


main()
