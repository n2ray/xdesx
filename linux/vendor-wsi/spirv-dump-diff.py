#!/usr/bin/env python3
"""What does one DXVK version's SPIR-V use that another's never does?

Two shader dumps (DXVK_SHADER_DUMP_PATH) are not comparable module by module: the same D3D shader comes
out named by DXVK's own key in 2.6.2 and by a debug name in 3.x, and the two compilers emit completely
different words for it. What is comparable is the vocabulary: for each dump, which opcodes, which
GLSL.std.450 extended instructions, which capabilities and which extensions appear *at all*, and in how
many modules. A construct that only one side uses is a candidate for a driver that only one side breaks,
and that list is short enough to test one at a time.

    spirv-dump-diff.py dump/A dump/B [--limit N]
    spirv-dump-diff.py --pair dump/A dump/B [--module-prefix VS_]

The first form is the coarse survey. The second form pairs the two dumps by their DXBC input (the dumps
keep the D3D bytecode beside each module, so sha1 of the .dxbc names the same shader in both), and asks
per pair: which opcodes, decorations, capabilities, extensions and extended instructions does B's module
use that its A twin does not? Counted in "pairs where only B has it", so a construct that 3.0 emits in
every module sorts above one that shows up once.

Needs spirv-dis (SPIRV-Tools) on PATH.
"""
import argparse
import collections
import hashlib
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


DECORATION = re.compile(r"^Op(?:Member)?Decorate\s+%\S+(?:\s+\d+)?\s+(\w+)")


def vocabulary(text):
    """Instructions, decorations, capabilities, extensions and ext insts, with occurrence counts."""
    vocab = {kind: collections.Counter() for kind in
             ("opcode", "decoration", "capability", "extension", "extinst")}
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith(";"):
            continue
        # Strings (OpName, OpSourceExtension, ...) can contain anything; only the words outside them
        # are instructions.
        code = stripped.split('"')[0] if '"' in stripped else stripped
        if code.startswith("OpCapability "):
            vocab["capability"][code.split()[1]] += 1
            continue
        if code.startswith("OpExtension "):
            vocab["extension"][stripped.split('"')[1] if '"' in stripped else code.split()[1]] += 1
            continue
        match = DECORATION.match(code)
        if match:
            vocab["decoration"][match.group(1)] += 1
            continue
        if "OpExtInst " in code:
            match = EXT.search(code)
            if match:
                vocab["extinst"][match.group(1)] += 1
        for match in OP.finditer(code):
            vocab["opcode"][match.group(1)] += 1
    return vocab


def pair_modules(a_root, b_root):
    """Pair the dumps by their DXBC input: the .dxbc beside each module is the shader both compiled."""
    def index(root):
        found = {}
        for path in modules(root):
            dxbc = path[:-len(".spv")] + ".dxbc"
            if os.path.exists(dxbc):
                with open(dxbc, "rb") as f:
                    found.setdefault(hashlib.sha1(f.read()).hexdigest(), []).append(path)
        return found

    a, b = index(a_root), index(b_root)
    pairs = [(a[h][0], b[h][0]) for h in sorted(set(a) & set(b))]
    return pairs, len(set(a) ^ set(b))


def paired(a_root, b_root, prefix, per_pair):
    pairs, unpaired = pair_modules(a_root, b_root)
    pairs = [(x, y) for x, y in pairs if os.path.basename(x).startswith(prefix)]
    print(f"{len(pairs)} pair(s) by DXBC input, {unpaired} module(s) unpaired")
    if not pairs:
        sys.exit("nothing to pair")

    tally = {kind: collections.defaultdict(lambda: [0, 0, 0]) for kind in
             ("opcode", "decoration", "capability", "extension", "extinst")}
    rows = []
    for a_path, b_path in pairs:
        a_vocab, b_vocab = vocabulary(disassemble(a_path)), vocabulary(disassemble(b_path))
        only_b = set()
        for kind, counts in tally.items():
            a_side, b_side = set(a_vocab[kind]), set(b_vocab[kind])
            for name in a_side | b_side:
                flag = counts[name]
                if name in b_side and name in a_side:
                    flag[2] += 1
                elif name in b_side:
                    flag[0] += 1
                    only_b.add(f"{kind}:{name}" if kind != "opcode" else name)
                else:
                    flag[1] += 1
        rows.append((os.path.basename(a_path), os.path.basename(b_path), sorted(only_b)))

    for kind in ("capability", "extension", "extinst", "decoration", "opcode"):
        exclusive = [(name, flag) for name, flag in tally[kind].items() if flag[0] or flag[1]]
        if not exclusive:
            continue
        print(f"\n{kind}: present in exactly one side of a pair")
        exclusive.sort(key=lambda row: (-row[1][0], -row[1][1], row[0]))
        print("  only B (3.0)              only A (2.6.2)      both")
        for name, (b_only, a_only, both) in exclusive:
            print(f"  {name:<28} {b_only:>4}              {a_only:>4}          {both:>4}")
    if per_pair:
        print("\nwhat each pair's 3.0 module has and its 2.6.2 twin does not")
        for a_name, b_name, only_b in rows:
            print(f"  {a_name} -> {b_name}")
            print(f"    {', '.join(only_b) if only_b else '(nothing)'}")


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
    parser.add_argument("--pair", action="store_true",
                        help="pair the dumps by DXBC input and diff each pair instead of surveying")
    parser.add_argument("--module-prefix", default="", help="with --pair: only pairs whose A module starts so")
    parser.add_argument("--per-pair", action="store_true", help="with --pair: also list each pair's B-only names")
    args = parser.parse_args()

    for root in (args.a, args.b):
        if not os.path.isdir(root):
            sys.exit(f"no such directory: {root}")

    if args.pair:
        paired(args.a, args.b, args.module_prefix, args.per_pair)
        return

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
