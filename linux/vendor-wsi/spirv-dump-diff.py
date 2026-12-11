#!/usr/bin/env python3
"""What does one DXVK version's SPIR-V use that another's never does?

Two shader dumps (DXVK_SHADER_DUMP_PATH) are not comparable module by module: the same D3D shader comes
out named by DXVK's own key in 2.6.2 and by a debug name in 3.x, and the two compilers emit completely
different words for it. What is comparable is the vocabulary: for each dump, which opcodes, which
GLSL.std.450 extended instructions, which capabilities and which extensions appear *at all*, and in how
many modules. A construct that only one side uses is a candidate for a driver that only one side breaks,
and that list is short enough to test one at a time.

    spirv-dump-diff.py dump/A dump/B [--limit N]

Needs spirv-dis (SPIRV-Tools) on PATH. Prints, in order: the module count and SPIR-V versions, the
capabilities and extensions of each side, the extended instructions each side uses, and the opcodes
present in exactly one side, most-used first.
"""
import argparse
import collections
import os
import re
import struct
import subprocess
import sys

OP = re.compile(r"\bOp([A-Z][A-Za-z0-9_]*)")
EXT = re.compile(r"\bOpExtInst\s+%\S+\s+%\S+\s+([A-Za-z0-9_]+)")


def modules(root):
    for dirpath, _dirs, files in os.walk(root):
        for name in sorted(files):
            if name.endswith(".spv"):
                yield os.path.join(dirpath, name)


def disassemble(path):
    result = subprocess.run(["spirv-dis", "--no-color", path],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        raise RuntimeError(f"spirv-dis failed on {path}: {result.stderr.decode(errors='replace').strip()}")
    return result.stdout.decode(errors="replace")


def survey(root):
    """Capabilities, extensions, and how many modules use each opcode / extended instruction."""
    stats = {
        "modules": 0,
        "words": 0,
        "versions": collections.Counter(),
        "capability": collections.Counter(),
        "extension": collections.Counter(),
        "extinst": collections.Counter(),
        "opcode": collections.Counter(),
    }
    for path in modules(root):
        text = disassemble(path)
        stats["modules"] += 1
        stats["words"] += os.path.getsize(path) // 4
        used = set()
        exts = set()
        caps = set()
        ext_insts = set()
        with open(path, "rb") as f:
            header = f.read(8)
        if len(header) == 8:
            words = struct.unpack("<II", header)
            if words[0] == 0x07230203:
                stats["versions"][f"{words[1] >> 16}.{(words[1] >> 8) & 0xFF}"] += 1
        for line in text.splitlines():
            stripped = line.strip()
            if not stripped or stripped.startswith(";"):
                continue
            # Strings (OpName, OpSourceExtension, ...) can contain anything; only the words outside them
            # are instructions.
            code = stripped.split('"')[0] if '"' in stripped else stripped
            if code.startswith("OpCapability "):
                caps.add(code.split()[1])
            elif code.startswith("OpExtension "):
                exts.add(stripped.split('"')[1] if '"' in stripped else code.split()[1])
            elif "OpExtInst " in code:
                match = EXT.search(code)
                if match:
                    ext_insts.add(match.group(1))
            for match in OP.finditer(code):
                used.add(match.group(1))
        for name in caps:
            stats["capability"][name] += 1
        for name in exts:
            stats["extension"][name] += 1
        for name in ext_insts:
            stats["extinst"][name] += 1
        for name in used:
            stats["opcode"][name] += 1
    return stats


def show(title, a, b, total_a, total_b):
    print(f"\n{title}")
    if not a and not b:
        print("  (neither side uses one)")
        return
    rows = []
    for name in set(a) | set(b):
        if name in ("ExtInstImport", "ExtInst"):     # the envelope, not the instruction
            continue
        rows.append((a.get(name, 0), b.get(name, 0), name))
    rows.sort(key=lambda r: (-(r[1] - r[0]), -max(r[1], r[0]), r[2]))
    only = [r for r in rows if r[0] == 0 or r[1] == 0]
    common = [r for r in rows if r[0] and r[1]]
    for a_n, b_n, name in only:
        print(f"  only {('B' if a_n == 0 else 'A')}: {name:<28} A {a_n:>4}/{total_a}  B {b_n:>4}/{total_b}")
    if common:
        shared = ", ".join(f"{name} {min(a_n, b_n)}" for a_n, b_n, name in common[:12])
        print(f"  both  : {shared}{' ...' if len(common) > 12 else ''}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("a", help="dump of the version that works")
    parser.add_argument("b", help="dump of the version that loses the device")
    parser.add_argument("--limit", type=int, default=0, help="only the first N modules of each dump")
    args = parser.parse_args()

    for root in (args.a, args.b):
        if not os.path.isdir(root):
            sys.exit(f"no such directory: {root}")

    a = survey(args.a)
    b = survey(args.b)
    for stats, label in ((a, "A"), (b, "B")):
        print(f"{label} {args.a if label == 'A' else args.b}: {stats['modules']} module(s), "
              f"{stats['words']} words, SPIR-V {dict(stats['versions'])}")
    if not a["modules"] or not b["modules"]:
        sys.exit("one of the dumps is empty - nothing to compare")

    show("capabilities", a["capability"], b["capability"], a["modules"], b["modules"])
    show("extensions", a["extension"], b["extension"], a["modules"], b["modules"])
    show("GLSL.std.450 / other extended instructions",
         a["extinst"], b["extinst"], a["modules"], b["modules"])
    show("opcodes", a["opcode"], b["opcode"], a["modules"], b["modules"])


if __name__ == "__main__":
    main()
