#!/usr/bin/env python3
"""Turn a DXVK shader dump into the inputs spirv-run wants.

A dumped module is not runnable on its own: a fragment shader needs a vertex shader that writes the
varyings it reads, and a set of modules needs a list that says which pair makes which pipeline. Both are
derivable from the dump, which is what this does.

    shader-set.py stubs  DUMP OUT_DIR        one vertex stub per distinct fragment input signature
    shader-set.py batch  DUMP OUT_DIR LIST   one pipeline per module: VS + stub.frag, or stub + FS
    shader-set.py links  DUMP                every vertex/fragment pair whose interface actually matches

`stubs` needs glslangValidator on PATH; it is the only step that writes shader code of its own. The stubs
are compiled for Vulkan 1.1, which every driver here accepts.

The dump is a DXVK_SHADER_DUMP_PATH directory: <name>.spv next to the <name>.dxbc it came from.
"""
import os
import re
import subprocess
import sys

STUB_FRAGMENT = """#version 450
layout(location = 0) out vec4 color;
void main() { color = vec4(0.25, 0.5, 0.75, 1.0); }
"""

STUB_VERTEX = """#version 450
void main() {
  vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
  gl_Position = vec4(p * 2.0 - 1.0, 0.5, 1.0);
}
"""


def disassemble(path):
    return subprocess.run(["spirv-dis", path], stdout=subprocess.PIPE, check=True).stdout.decode()


def parse(path):
    """(stage, varyings) — varyings as (storage, location, component, type) without builtins."""
    types, location, component, builtin, variables, stage = {}, {}, {}, set(), [], None
    for line in disassemble(path).splitlines():
        line = line.strip()
        if not line or line.startswith(";"):
            continue
        m = re.match(r"%?(\S+)?\s*=\s*(Op\w+)(.*)", line)
        target, op, rest = (m.group(1).lstrip("%"), m.group(2), m.group(3)) if m and m.group(1) else \
                           (None, line.split()[0], " ".join(line.split()[1:]))
        tok = [t.lstrip("%") if t.startswith("%") else t for t in rest.split()]
        if op == "OpEntryPoint":
            stage = tok[0]
        elif op in ("OpTypeFloat", "OpTypeVector", "OpTypePointer"):
            types[target] = (op, tok)
        elif op == "OpDecorate" and len(tok) >= 3:
            if tok[1] == "Location":
                location[tok[0]] = int(tok[2])
            elif tok[1] == "Component":
                component[tok[0]] = int(tok[2])
            elif tok[1] == "BuiltIn":
                builtin.add(tok[0])
        elif op == "OpVariable" and len(tok) >= 2 and tok[1] in ("Input", "Output"):
            variables.append((target, tok[0], tok[1]))
    out = []
    for target, pointer, storage in variables:
        if target in builtin or target not in location or pointer not in types:
            continue
        pointee = types.get(types[pointer][1][1])
        if not pointee:
            continue
        if pointee[0] == "OpTypeVector":
            base = types.get(pointee[1][0])
            count = int(pointee[1][1])
            if not base or base[0] != "OpTypeFloat":
                continue
            name = "float" if count == 1 else f"vec{count}"
        else:
            name = "float"
        out.append((storage, location[target], component.get(target, 0), name))
    return stage, sorted(out)


def is_vertex(name):
    return name.split(".")[0].split("_")[0].upper() in ("VS", "VERTEX")


def compile_glsl(source, out, stage):
    path = out + ".glsl"
    with open(path, "w") as f:
        f.write(source)
    result = subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.1", "-S", stage, path,
                             "-o", out], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        sys.exit(f"glslangValidator failed for {path}:\n{result.stdout.decode()}")


def vertex_stub_for(signature):
    """A full-screen triangle that writes exactly the varyings a fragment module reads."""
    body = ["#version 450"]
    for loc, comp, name in signature:
        qualifier = f"location = {loc}" + (f", component = {comp}" if comp else "")
        body.append(f"layout({qualifier}) out {name} v{loc}_{comp};")
    body.append("void main() {")
    body.append("  vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);")
    body.append("  gl_Position = vec4(p * 2.0 - 1.0, 0.5, 1.0);")
    for loc, comp, name in signature:
        components = {"float": 1, "vec2": 2, "vec3": 3, "vec4": 4}[name]
        values = ", ".join(f"{0.25 + 0.25 * i}" for i in range(components))
        body.append(f"  v{loc}_{comp} = {name}({values});")
    body.append("}")
    return "\n".join(body) + "\n"


def stub_name(signature):
    return "for-" + ("-".join(f"{l}.{c}{n}" for l, c, n in signature) if signature else "nothing")


def command_stubs(dump, out):
    os.makedirs(out, exist_ok=True)
    compile_glsl(STUB_FRAGMENT, os.path.join(out, "stub.frag.spv"), "frag")
    compile_glsl(STUB_VERTEX, os.path.join(out, "stub.vert.spv"), "vert")
    written = {}
    for name in sorted(os.listdir(dump)):
        if not name.endswith(".spv") or is_vertex(name):
            continue
        stage, varyings = parse(os.path.join(dump, name))
        signature = tuple((loc, comp, type_name) for storage, loc, comp, type_name in varyings
                          if storage == "Input")
        if signature not in written:
            path = os.path.join(out, stub_name(signature) + ".vert.spv")
            compile_glsl(vertex_stub_for(signature), path, "vert")
            written[signature] = os.path.basename(path)
        print(f"{name:<48} -> {written[signature]}")


def command_batch(dump, stub_dir, out):
    rows = []
    for name in sorted(os.listdir(dump)):
        if not name.endswith(".spv"):
            continue
        stage, varyings = parse(os.path.join(dump, name))
        if is_vertex(name):
            rows.append(f"{dump}/{name}|{stub_dir}/stub.frag.spv|{name[:-4]}")
            continue
        signature = tuple((loc, comp, type_name) for storage, loc, comp, type_name in varyings
                          if storage == "Input")
        rows.append(f"{stub_dir}/{stub_name(signature)}.vert.spv|{dump}/{name}|{name[:-4]}")
    with open(out, "w") as f:
        f.write("\n".join(rows) + "\n")
    print(f"{len(rows)} pipeline(s) -> {out}")


def command_links(dump):
    vertex, fragment = {}, {}
    for name in sorted(os.listdir(dump)):
        if not name.endswith(".spv"):
            continue
        stage, varyings = parse(os.path.join(dump, name))
        if stage == "Vertex":
            vertex[name] = {(l, c, t) for storage, l, c, t in varyings if storage == "Output"}
        elif stage == "Fragment":
            fragment[name] = {(l, c, t) for storage, l, c, t in varyings if storage == "Input"}
    pairs = 0
    for fragment_name, needed in sorted(fragment.items()):
        for vertex_name, provided in sorted(vertex.items()):
            if needed <= provided:
                print(f"{vertex_name}|{fragment_name}")
                pairs += 1
    print(f"{pairs} linked pair(s) from {len(vertex)} vertex and {len(fragment)} fragment modules",
          file=sys.stderr)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    command, dump = sys.argv[1], sys.argv[2]
    if command == "stubs":
        command_stubs(dump, sys.argv[3])
    elif command == "batch":
        command_batch(dump, sys.argv[3], sys.argv[4])
    elif command == "links":
        command_links(dump)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
