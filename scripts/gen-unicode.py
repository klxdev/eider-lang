#!/usr/bin/env python3
"""Writes std/unicode_data.ei, the property tables of std/unicode, from the Unicode
Character Database.

    python3 scripts/gen-unicode.py <ucd-dir> [-o std/unicode_data.ei]

<ucd-dir> holds the files of one Unicode version laid out as on unicode.org
(https://www.unicode.org/Public/16.0.0/ucd/):

    UnicodeData.txt  DerivedCoreProperties.txt  DerivedNormalizationProps.txt
    CompositionExclusions.txt  CaseFolding.txt  PropList.txt
    auxiliary/GraphemeBreakProperty.txt  auxiliary/WordBreakProperty.txt
    emoji/emoji-data.txt

The output depends only on those files: running the script twice gives the same bytes, and
the version in the module comes from the files' own headers. The script checks the data
against what std/unicode computes instead of looking up (Hangul syllables, the composition
exclusions) and stops if they disagree.

Why the tables are code. An Eider constant is an integer, a bool or a str; a str constant's
length is found by scanning it, and an array or List constant is built again at each use. So
a table here is a function: a balanced tree of `if c < BOUND` over the sorted ranges, with
the value (or a small expression of `c`) at each leaf. A lookup is about log2(ranges)
comparisons and reads no memory. A big tree is cut into chunks of CHUNK leaves, each a
function of its own that is reached through a function value: the optimizer then compiles
the chunks one at a time instead of merging them into one function, which takes clang's -O2
tens of seconds for a function of ten thousand branches.
"""

import os
import sys

CHUNK = 256          # leaves per chunk function
SPLIT_ABOVE = 384    # trees with more leaves than this are chunked
HANGUL_BASE = 0xAC00
HANGUL_END = 0xD7A3
MAX = 0x110000

GC = ["Cn", "Lu", "Ll", "Lt", "Lm", "Lo", "Mn", "Mc", "Me", "Nd", "Nl", "No", "Pc", "Pd",
      "Ps", "Pe", "Pi", "Pf", "Po", "Sm", "Sc", "Sk", "So", "Zs", "Zl", "Zp", "Cc", "Cf",
      "Cs", "Co"]
GCB = ["Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator", "Prepend",
       "SpacingMark", "L", "V", "T", "LV", "LVT"]
WB = ["Other", "CR", "LF", "Newline", "Extend", "ZWJ", "Regional_Indicator", "Format",
      "Katakana", "Hebrew_Letter", "ALetter", "Single_Quote", "Double_Quote", "MidNumLet",
      "MidLetter", "MidNum", "Numeric", "ExtendNumLet", "WSegSpace"]
INCB = ["None", "Consonant", "Extend", "Linker"]

# bits of info()
INFO_ALPHA, INFO_UPPER, INFO_LOWER, INFO_SPACE = 32, 64, 128, 256
# bits of grapheme_class() and word_class()
GB_PICT, GB_INCB_SHIFT = 16, 5
GB_SYLLABLE = 15     # a precomposed Hangul syllable: LV or LVT by arithmetic
WB_PICT = 32
# bits of norm_props() above the combining class
NFD_NO, NFKD_NO, NFC_NO, NFC_MAYBE, NFKC_NO, NFKC_MAYBE = 256, 512, 1024, 2048, 4096, 8192
COMPAT = 1 << 63


def die(msg):
    sys.stderr.write("gen-unicode: " + msg + "\n")
    sys.exit(1)


class Ucd:
    def __init__(self, root):
        self.root = root
        self.versions = set()

    def lines(self, name):
        path = os.path.join(self.root, name)
        if not os.path.isfile(path):
            die("missing " + path)
        with open(path, encoding="utf-8") as f:
            first = True
            for raw in f:
                if first:
                    first = False
                    # "# PropList-16.0.0.txt"; emoji-data.txt and UnicodeData.txt have none
                    head = raw.strip()
                    if head.startswith("# ") and head.endswith(".txt") and "-" in head:
                        v = head[2:-4].rsplit("-", 1)[1]
                        if v.replace(".", "").isdigit():
                            self.versions.add(v)
                line = raw.split("#", 1)[0].strip()
                if line:
                    yield [f.strip() for f in line.split(";")]

    def props(self, name):
        """(lo, hi, fields after the range) of a property file."""
        for f in self.lines(name):
            r = f[0].split("..")
            lo = int(r[0], 16)
            hi = int(r[-1], 16)
            yield lo, hi, f[1:]


def load(root):
    ucd = Ucd(root)
    d = {}
    gc = [0] * MAX
    ccc = {}
    decomp = {}
    upper, lower, title = {}, {}, {}
    first = None
    for f in ucd.lines("UnicodeData.txt"):
        cp = int(f[0], 16)
        cat = GC.index(f[2])
        if f[1].endswith(", First>"):
            first = cp
            continue
        lo = cp
        if f[1].endswith(", Last>"):
            lo = first
        for c in range(lo, cp + 1):
            gc[c] = cat
        if int(f[3]) != 0:
            ccc[cp] = int(f[3])
        if f[5]:
            parts = f[5].split()
            compat = parts[0].startswith("<")
            if compat:
                parts = parts[1:]
            decomp[cp] = (compat, [int(p, 16) for p in parts])
        if f[12]:
            upper[cp] = int(f[12], 16)
        if f[13]:
            lower[cp] = int(f[13], 16)
        # an empty title field means "the same as the uppercase mapping"
        t = int(f[14], 16) if f[14] else upper.get(cp, cp)
        if t != cp:
            title[cp] = t
    d.update(gc=gc, ccc=ccc, decomp=decomp, upper=upper, lower=lower, title=title)

    def flagset(name, prop):
        s = set()
        for lo, hi, f in ucd.props(name):
            if f[0] == prop:
                s.update(range(lo, hi + 1))
        return s

    d["alpha"] = flagset("DerivedCoreProperties.txt", "Alphabetic")
    d["isupper"] = flagset("DerivedCoreProperties.txt", "Uppercase")
    d["islower"] = flagset("DerivedCoreProperties.txt", "Lowercase")
    d["space"] = flagset("PropList.txt", "White_Space")
    d["pict"] = flagset("emoji/emoji-data.txt", "Extended_Pictographic")

    incb = {}
    for lo, hi, f in ucd.props("DerivedCoreProperties.txt"):
        if f[0] == "InCB":
            for c in range(lo, hi + 1):
                incb[c] = INCB.index(f[1])
    d["incb"] = incb

    def classes(name, names):
        m = {}
        for lo, hi, f in ucd.props(name):
            k = names.index(f[0])
            for c in range(lo, hi + 1):
                m[c] = k
        return m

    d["gcb"] = classes("auxiliary/GraphemeBreakProperty.txt", GCB)
    d["wb"] = classes("auxiliary/WordBreakProperty.txt", WB)

    qc = {}
    full_excl = set()
    for lo, hi, f in ucd.props("DerivedNormalizationProps.txt"):
        bit = 0
        if f[0] == "NFD_QC" and f[1] == "N":
            bit = NFD_NO
        elif f[0] == "NFKD_QC" and f[1] == "N":
            bit = NFKD_NO
        elif f[0] == "NFC_QC":
            bit = NFC_NO if f[1] == "N" else NFC_MAYBE
        elif f[0] == "NFKC_QC":
            bit = NFKC_NO if f[1] == "N" else NFKC_MAYBE
        elif f[0] == "Full_Composition_Exclusion":
            full_excl.update(range(lo, hi + 1))
        if bit:
            for c in range(lo, hi + 1):
                qc[c] = qc.get(c, 0) | bit
    d["qc"] = qc
    d["full_excl"] = full_excl
    d["excl"] = set(int(f[0], 16) for f in ucd.lines("CompositionExclusions.txt"))

    fold = {}
    for f in ucd.lines("CaseFolding.txt"):
        if f[1] in ("C", "S"):
            fold[int(f[0], 16)] = int(f[2], 16)
    d["fold"] = fold

    if len(ucd.versions) != 1:
        die("the files are of more than one Unicode version: " + ", ".join(sorted(ucd.versions)))
    d["version"] = ucd.versions.pop()
    return d


# ---- trees

def hexs(n):
    return "0x%X" % n


def segments(values, default):
    """values: {key: leaf text} -> [(start, text)], a partition of 0.. into runs of one
    leaf text, the gaps holding `default`."""
    segs = []
    prev_key = -1
    prev_text = None
    for k in sorted(values):
        if k != prev_key + 1 and prev_text != default:
            segs.append((prev_key + 1, default))
            prev_text = default
        if values[k] != prev_text:
            segs.append((k, values[k]))
            prev_text = values[k]
        prev_key = k
    if prev_text != default:
        segs.append((prev_key + 1, default))
    if not segs or segs[0][0] != 0:
        segs.insert(0, (0, default))
    return segs


def tree(segs, lo, hi, leaf):
    if hi - lo == 1:
        return leaf(lo)
    mid = (lo + hi) // 2
    cond = "if c < " + hexs(segs[mid][0])
    a = tree(segs, lo, mid, leaf)
    b = tree(segs, mid, hi, leaf)
    if hi - lo <= 4:
        return "%s { %s } else { %s }" % (cond, a, b)
    return "%s {\n%s\n} else {\n%s\n}" % (cond, a, b)


class Out:
    def __init__(self):
        self.parts = []
        self.stats = []

    def table(self, name, doc, values, default, ret="u32", arg="u32", pub=True):
        segs = segments(values, default)
        self.stats.append((name, len(segs)))
        vis = "pub " if pub else ""
        sig = "fn %s(c: %s) -> %s" % (name, arg, ret)
        text = "".join("/// " + line + "\n" if line else "///\n" for line in doc.split("\n"))
        if len(segs) <= SPLIT_ABOVE:
            body = tree(segs, 0, len(segs), lambda i: segs[i][1])
            self.parts.append("%s%s%s {\n%s\n}\n" % (text, vis, sig, body))
            return
        chunks = [(i, min(i + CHUNK, len(segs))) for i in range(0, len(segs), CHUNK)]
        fns = []
        for n, (a, b) in enumerate(chunks):
            body = tree(segs, a, b, lambda i: segs[i][1])
            fns.append("fn %s_%d(c: %s) -> %s {\n%s\n}\n" % (name, n, arg, ret, body))
        tops = [(segs[a][0], "%s_%d" % (name, n)) for n, (a, b) in enumerate(chunks)]
        pick = tree(tops, 0, len(tops), lambda i: tops[i][1])
        self.parts.append(
            "%s%s%s {\n    let f = %s_pick(c)\n    f(c)\n}\n\n"
            "// the chunk of %s's tree that holds `c`\n"
            "fn %s_pick(c: %s) -> fn(%s) -> %s {\n%s\n}\n\n%s"
            % (text, vis, sig, name, name, name, arg, arg, ret, pick, "\n".join(fns)))


def run_leaves(mapping, single):
    """Leaf texts for a code point -> code point mapping, with runs folded into one
    expression of `c`: a constant offset over consecutive code points, or every second code
    point mapped to its neighbour (the Latin Extended pattern: upper, lower, upper, ...).
    `single(expr)` wraps the expression that gives the mapped code point."""
    out = {}
    keys = sorted(mapping)
    i = 0
    while i < len(keys):
        k = keys[i]
        d = mapping[k] - k
        # consecutive code points with one offset
        j = i
        while j + 1 < len(keys) and keys[j + 1] == keys[j] + 1 and mapping[keys[j + 1]] - keys[j + 1] == d:
            j += 1
        # every second code point, offset +1 or -1, the ones between unmapped
        a = i
        if d in (1, -1):
            while a + 1 < len(keys) and keys[a + 1] == keys[a] + 2 and mapping[keys[a + 1]] - keys[a + 1] == d:
                a += 1
        if a - i > j - i and a > i:
            if d == 1:
                expr = "c | 1" if k % 2 == 0 else "c + (c & 1)"
            else:
                expr = "c - (c & 1)" if k % 2 == 1 else "(c - 1) + (c & 1)"
            for c in range(k, keys[a] + 1):
                out[c] = single(expr)
            i = a + 1
            continue
        if j - i >= 2:
            expr = "c + " + hexs(d) if d >= 0 else "c - " + hexs(-d)
            for c in range(k, keys[j] + 1):
                out[c] = single(expr)
            i = j + 1
            continue
        out[k] = single(hexs(mapping[k]))
        i += 1
    return out


def check_run_leaves(mapping, leaves, unwrap):
    """Evaluates every leaf expression in Python and compares with the mapping."""
    for c, text in leaves.items():
        got = eval(unwrap(text), {"c": c})
        want = mapping.get(c, c)
        if got != want:
            die("internal: leaf %s gives %X for %X, not %X" % (text, got, c, want))


# ---- what std/unicode.ei decides without a table

def check_fast_paths(d, comp):
    """std/unicode.ei answers for the low code points itself, and relies on a few facts
    about where the data starts. Each is checked here, so data of a later version that
    breaks one stops the script instead of giving a wrong module."""
    def need(ok, what):
        if not ok:
            die("std/unicode.ei assumes that " + what + "; this data disagrees")

    letters = set(range(0x41, 0x5B)) | set(range(0x61, 0x7B))
    for c in range(0x300):
        # FIRST_MARK, and `plain` in quick_check
        need(c not in d["ccc"], "code points below U+0300 have combining class 0 (U+%04X)" % c)
        need(d["qc"].get(c, 0) & (NFC_NO | NFC_MAYBE) == 0, "NFC changes nothing below U+0300 (U+%04X)" % c)
        if c < 0xC0:
            need(d["qc"].get(c, 0) & NFD_NO == 0 and (c not in d["decomp"] or d["decomp"][c][0]),
                 "nothing below U+00C0 has a canonical decomposition (U+%04X)" % c)
        if c < 0xA0:
            need(c not in d["qc"] and c not in d["decomp"], "nothing below U+00A0 has a decomposition (U+%04X)" % c)
        # ascii_grapheme_class
        if c == 13:
            want = "CR"
        elif c == 10:
            want = "LF"
        elif c < 32 or 127 <= c < 160 or c == 0xAD:
            want = "Control"
        else:
            want = "Other"
        need(GCB[d["gcb"].get(c, 0)] == want, "U+%04X has Grapheme_Cluster_Break %s" % (c, want))
        need((c in d["pict"]) == (c in (0xA9, 0xAE)), "only U+00A9 and U+00AE are Extended_Pictographic below U+0300")
        need(d["incb"].get(c, 0) == 0, "no code point below U+0300 has Indic_Conjunct_Break (U+%04X)" % c)
    for key in comp:
        need(key >> 21 >= 0x300, "the second code point of a composing pair is U+0300 or above")
    for c in range(128):
        # ascii_word_class
        if c in letters:
            want = "ALetter"
        elif 0x30 <= c <= 0x39:
            want = "Numeric"
        else:
            want = {32: "WSegSpace", 10: "LF", 13: "CR", 11: "Newline", 12: "Newline", 34: "Double_Quote",
                    39: "Single_Quote", 46: "MidNumLet", 58: "MidLetter", 44: "MidNum", 59: "MidNum",
                    95: "ExtendNumLet"}.get(c, "Other")
        need(WB[d["wb"].get(c, 0)] == want, "U+%04X has Word_Break %s" % (c, want))
        need(c not in d["pict"], "no ASCII character is Extended_Pictographic")
        # the ASCII branches of the property and case functions
        need((c in d["alpha"]) == (c in letters), "the ASCII Alphabetic characters are the letters")
        need((c in d["isupper"]) == (0x41 <= c <= 0x5A), "the ASCII Uppercase characters are A to Z")
        need((c in d["islower"]) == (0x61 <= c <= 0x7A), "the ASCII Lowercase characters are a to z")
        need((c in d["space"]) == (c == 32 or 9 <= c <= 13), "ASCII White_Space is U+0020 and U+0009 to U+000D")
        need((GC[d["gc"][c]][0] == "N") == (0x30 <= c <= 0x39), "the ASCII numbers are 0 to 9")
        need(d["upper"].get(c, c) == (c - 32 if 0x61 <= c <= 0x7A else c), "ASCII uppercase mapping is a-z to A-Z")
        need(d["title"].get(c, c) == (c - 32 if 0x61 <= c <= 0x7A else c), "ASCII titlecase mapping is a-z to A-Z")
        need(d["lower"].get(c, c) == (c + 32 if 0x41 <= c <= 0x5A else c), "ASCII lowercase mapping is A-Z to a-z")
        need(d["fold"].get(c, c) == (c + 32 if 0x41 <= c <= 0x5A else c), "ASCII case folding is A-Z to a-z")
    for c in range(MAX):
        need((GC[d["gc"][c]] == "Cc") == (c < 32 or 127 <= c < 160), "the control characters are U+0000 to U+001F and U+007F to U+009F")


# ---- the tables

def build(d):
    out = Out()
    gc = d["gcb"]

    # info: general category and the binary properties
    info = {}
    for c in range(MAX):
        v = d["gc"][c]
        if c in d["alpha"]:
            v |= INFO_ALPHA
        if c in d["isupper"]:
            v |= INFO_UPPER
        if c in d["islower"]:
            v |= INFO_LOWER
        if c in d["space"]:
            v |= INFO_SPACE
        if v:
            info[c] = str(v)
    out.table("info", "The general category of `c` (bits 0 to 4: an index into CATEGORIES) and its\n"
              "binary properties: INFO_ALPHABETIC, INFO_UPPERCASE, INFO_LOWERCASE, INFO_WHITE_SPACE.",
              info, "0")

    # grapheme_class: Hangul syllables are one range, told apart by arithmetic
    for c in range(HANGUL_BASE, HANGUL_END + 1):
        want = GCB.index("LV") if (c - HANGUL_BASE) % 28 == 0 else GCB.index("LVT")
        if gc.get(c) != want:
            die("Hangul syllable %X is not %s in GraphemeBreakProperty.txt" % (c, GCB[want]))
    for c, k in gc.items():
        if GCB[k] in ("LV", "LVT") and not HANGUL_BASE <= c <= HANGUL_END:
            die("LV or LVT outside the Hangul syllables: %X" % c)
    gb = {}
    for c in range(MAX):
        v = gc.get(c, 0)
        if HANGUL_BASE <= c <= HANGUL_END:
            v = GB_SYLLABLE
        if c in d["pict"]:
            v |= GB_PICT
        v |= d["incb"].get(c, 0) << GB_INCB_SHIFT
        if v:
            gb[c] = str(v)
    out.table("grapheme_class", "Grapheme_Cluster_Break of `c` (bits 0 to 3: GB_*; GB_SYLLABLE for a precomposed\n"
              "Hangul syllable, which is LV when (c - 0xAC00) % 28 == 0 and LVT otherwise),\n"
              "GB_PICTOGRAPHIC for Extended_Pictographic, and Indic_Conjunct_Break in bits 5 and 6\n"
              "(INCB_*).", gb, "0")

    wb = {}
    for c in range(MAX):
        v = d["wb"].get(c, 0)
        if c in d["pict"]:
            v |= WB_PICT
        if v:
            wb[c] = str(v)
    out.table("word_class", "Word_Break of `c` (bits 0 to 4: WB_*) and WB_PICTOGRAPHIC for\nExtended_Pictographic.",
              wb, "0")

    # norm_props: combining class and the quick-check properties
    for c in range(HANGUL_BASE, HANGUL_END + 1):
        if d["qc"].get(c, 0) != NFD_NO | NFKD_NO:
            die("Hangul syllable %X: unexpected quick-check values" % c)
    np = {}
    for c in set(d["ccc"]) | set(d["qc"]):
        np[c] = str(d["ccc"].get(c, 0) | d["qc"].get(c, 0))
    out.table("norm_props", "Canonical_Combining_Class of `c` (bits 0 to 7) and the quick-check properties:\n"
              "NFD_NO, NFKD_NO, NFC_NO, NFC_MAYBE, NFKC_NO, NFKC_MAYBE.", np, "0")

    # decomposition: one step of the mapping, packed
    dec = {}
    long_dec = {}
    singles = {False: {}, True: {}}
    for c, (compat, cps) in d["decomp"].items():
        if HANGUL_BASE <= c <= HANGUL_END:
            die("a Hangul syllable has a decomposition in UnicodeData.txt: %X" % c)
        if not compat and len(cps) > 2:
            die("canonical decomposition of %X has more than two code points" % c)
        if 0 in cps:
            die("decomposition of %X contains U+0000" % c)
        if len(cps) == 1:
            singles[compat][c] = cps[0]
        elif len(cps) <= 3:
            v = COMPAT if compat else 0
            for n, x in enumerate(cps):
                v |= x << (21 * n)
            dec[c] = hexs(v)
        else:
            dec[c] = hexs(COMPAT)
            long_dec[c] = '"' + "".join("\\u{%X}" % x for x in cps) + '"'
    for compat in (False, True):
        wrap = (lambda e: "0x8000000000000000 | ((%s) as u64)" % e) if compat else (lambda e: "(%s) as u64" % e)
        leaves = run_leaves(singles[compat], wrap)
        check_run_leaves(singles[compat], leaves,
                         lambda t: t.replace("0x8000000000000000 | ", "").replace(" as u64", ""))
        dec.update(leaves)
    out.table("decomposition", "One step of the Decomposition_Mapping of `c`, or 0 when it has none (Hangul\n"
              "syllables are not here: they decompose by arithmetic). Up to three code points of\n"
              "21 bits each, the first in the low bits; DECOMP_COMPAT (bit 63) marks a\n"
              "compatibility mapping. DECOMP_COMPAT alone: the mapping has more than three code\n"
              "points and is long_decomposition(c).", dec, "0", ret="u64")
    out.table("long_decomposition", "The compatibility mappings of more than three code points, as text; \"\" for any\n"
              "other `c`.", long_dec, '""', ret="str")

    # composition: primary composites
    full = set()
    comp = {}
    for c, (compat, cps) in d["decomp"].items():
        if compat:
            continue
        # excluded: listed, singletons, and non-starter decompositions
        if c in d["excl"] or len(cps) == 1 or c in d["ccc"] or cps[0] in d["ccc"]:
            full.add(c)
            continue
        key = cps[0] | (cps[1] << 21)
        if key in comp:
            die("two primary composites for one pair: %X" % c)
        comp[key] = hexs(c)
    if full != d["full_excl"]:
        die("Full_Composition_Exclusion differs from what CompositionExclusions.txt and UnicodeData.txt give")
    out.table("composition", "The primary composite of a pair of code points, or 0: `c` is the first code\n"
              "point in bits 0 to 20 and the second in bits 21 to 41. Composition exclusions are\n"
              "left out, and so are Hangul syllables (arithmetic).", comp, "0", arg="u64")

    check_fast_paths(d, comp)

    # case
    ident = lambda e: e
    for name, key, what in (("upper", "upper", "Simple_Uppercase_Mapping"),
                            ("lower", "lower", "Simple_Lowercase_Mapping"),
                            ("fold", "fold", "Simple_Case_Folding (CaseFolding.txt, statuses C and S)")):
        leaves = run_leaves(d[key], ident)
        check_run_leaves(d[key], leaves, ident)
        out.table(name, "%s of `c` (`c` itself when it has none)." % what, leaves, "c")
    diff = dict((c, t) for c, t in d["title"].items() if t != d["upper"].get(c, c))
    diff.update((c, c) for c in d["upper"] if c not in d["title"])
    leaves = run_leaves(diff, ident)
    for c, text in leaves.items():
        if eval(text, {"c": c}) != diff.get(c):
            die("internal: title leaf %s for %X" % (text, c))
    out.table("title_special", "Simple_Titlecase_Mapping of `c` where it differs from upper(c), else 0.", leaves, "0")
    return out


HEADER = """\
//! std/unicode_data: the Unicode Character Database tables behind std/unicode, as functions.
//! Unicode {version}.
//!
//! GENERATED by scripts/gen-unicode.py from the Unicode Character Database. Do not edit:
//! change the script and run `python3 scripts/gen-unicode.py <ucd-dir>`.
//!
//! Each table is a balanced tree of comparisons over the sorted code point ranges, so a
//! lookup is about log2(ranges) comparisons and touches no memory (the script says why the
//! tables are code and not data). Programs use std/unicode; this module is its data and its
//! encoding may change with it.
//!
//! The data is derived from the Unicode Data Files (UnicodeData.txt,
//! DerivedCoreProperties.txt, DerivedNormalizationProps.txt, CompositionExclusions.txt,
//! CaseFolding.txt, PropList.txt, GraphemeBreakProperty.txt, WordBreakProperty.txt,
//! emoji-data.txt), which are Copyright (c) 1991-2024 Unicode, Inc. and distributed under
//! the Unicode License V3 (https://www.unicode.org/license.txt):
//!
//!     Permission is hereby granted, free of charge, to any person obtaining a copy of data
//!     files and any associated documentation (the "Data Files") or software and any
//!     associated documentation (the "Software") to deal in the Data Files or Software
//!     without restriction, including without limitation the rights to use, copy, modify,
//!     merge, publish, distribute, and/or sell copies of the Data Files or Software, and to
//!     permit persons to whom the Data Files or Software are furnished to do so, provided
//!     that either (a) this copyright and permission notice appear with all copies of the
//!     Data Files or Software, or (b) this copyright and permission notice appear in
//!     associated Documentation.
//!
//!     THE DATA FILES AND SOFTWARE ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
//!     EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//!     FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF THIRD PARTY RIGHTS.
//!
//!     IN NO EVENT SHALL THE COPYRIGHT HOLDER OR HOLDERS INCLUDED IN THIS NOTICE BE LIABLE
//!     FOR ANY CLAIM, OR ANY SPECIAL INDIRECT OR CONSEQUENTIAL DAMAGES, OR ANY DAMAGES
//!     WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF
//!     CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH
//!     THE USE OR PERFORMANCE OF THE DATA FILES OR SOFTWARE.
//!
//!     Except as contained in this notice, the name of a copyright holder shall not be used
//!     in advertising or otherwise to promote the sale, use or other dealings in these Data
//!     Files or Software without prior written authorization of the copyright holder.

/// The version of the Unicode Character Database the tables were generated from.
pub const VERSION: str = "{version}"
"""


def consts(prefix, names, start=0):
    return "".join("pub const %s%s: u32 = %d\n" % (prefix, n.upper(), i + start) for i, n in enumerate(names))


def render(d):
    out = build(d)
    parts = [HEADER.replace("{version}", d["version"])]
    parts.append("// ---- info()\n\n/// The general categories, in the order of info()'s index.\n"
                 "pub const CATEGORIES: str = \"%s\"\n" % " ".join(GC))
    parts.append(consts("GC_", GC))
    parts.append("pub const INFO_CATEGORY: u32 = 31\npub const INFO_ALPHABETIC: u32 = %d\n"
                 "pub const INFO_UPPERCASE: u32 = %d\npub const INFO_LOWERCASE: u32 = %d\n"
                 "pub const INFO_WHITE_SPACE: u32 = %d\n" % (INFO_ALPHA, INFO_UPPER, INFO_LOWER, INFO_SPACE))
    parts.append("// ---- grapheme_class()\n\n" + consts("GB_", GCB)
                 + "pub const GB_SYLLABLE: u32 = %d\npub const GB_CLASS: u32 = 15\n"
                   "pub const GB_PICTOGRAPHIC: u32 = %d\npub const GB_INCB_SHIFT: u32 = %d\n"
                 % (GB_SYLLABLE, GB_PICT, GB_INCB_SHIFT)
                 + consts("INCB_", INCB))
    parts.append("// ---- word_class()\n\n" + consts("WB_", WB)
                 + "pub const WB_CLASS: u32 = 31\npub const WB_PICTOGRAPHIC: u32 = %d\n" % WB_PICT)
    parts.append("// ---- norm_props()\n\npub const CCC: u32 = 255\npub const NFD_NO: u32 = %d\n"
                 "pub const NFKD_NO: u32 = %d\npub const NFC_NO: u32 = %d\npub const NFC_MAYBE: u32 = %d\n"
                 "pub const NFKC_NO: u32 = %d\npub const NFKC_MAYBE: u32 = %d\n"
                 % (NFD_NO, NFKD_NO, NFC_NO, NFC_MAYBE, NFKC_NO, NFKC_MAYBE))
    parts.append("// ---- decomposition()\n\npub const DECOMP_COMPAT: u64 = 0x8000000000000000\n"
                 "pub const DECOMP_MASK: u64 = 0x1FFFFF\n")
    parts.append("// ---- the tables\n")
    parts.extend(out.parts)
    return "\n".join(parts), out.stats


def main(argv):
    if len(argv) < 2 or argv[1].startswith("-"):
        die("usage: python3 scripts/gen-unicode.py <ucd-dir> [-o std/unicode_data.ei]")
    here = os.path.dirname(os.path.abspath(__file__))
    dest = os.path.join(here, "..", "std", "unicode_data.ei")
    if len(argv) == 4 and argv[2] == "-o":
        dest = argv[3]
    elif len(argv) != 2:
        die("usage: python3 scripts/gen-unicode.py <ucd-dir> [-o std/unicode_data.ei]")
    text, stats = render(load(argv[1]))
    with open(dest, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    total = 0
    for name, n in stats:
        total += n
        sys.stderr.write("%-20s %6d leaves\n" % (name, n))
    sys.stderr.write("%-20s %6d leaves, %d bytes -> %s\n" % ("total", total, len(text.encode("utf-8")), os.path.normpath(dest)))


if __name__ == "__main__":
    main(sys.argv)
