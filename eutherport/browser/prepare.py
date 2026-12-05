"""Stage clean toolchain inputs from the actual Atlantis release link command."""

import json, os, re, shlex, shutil, subprocess
from pathlib import Path

root = Path(__file__).resolve().parents[2]
build = root / "build/ps4"
tools = root / "build/eutherport/tools"
tools.mkdir(parents=True, exist_ok=True)
sdk = Path(os.environ.get("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain"))
src = Path(os.environ.get("EUTHERPORT_WASM", root.parent / "PS2_2_PS4/build/browser-compiler"))
for name in (
    "clang",
    "lld",
    "memfs",
    "python.wasm",
    "create-fself.wasm",
    "translator.js",
    "fself.js",
    "shared.js",
):
    if not (tools / name).is_file():
        shutil.copyfile(src / name, tools / name)
gen = Path(
    re.search(r"^gen:PATH=(.+)$", (build / "CMakeCache.txt").read_text(), re.M)[1]
)
subprocess.run(["cmake", "--build", build, "-j4"], check=True)
headers = (
    subprocess.check_output(
        [
            "clang",
            "--target=x86_64-pc-freebsd12-elf",
            "-nostdinc",
            "-I" + str(root / "runtime"),
            "-I" + str(gen),
            "-I" + str(sdk / "include"),
            "-M",
            str(gen / "chunk_00.c"),
        ],
        text=True,
    )
    .replace("\\\n", " ")
    .split(": ", 1)[1]
    .split()
)
header_map = {}
for name in headers:
    p = Path(name)
    if p.is_relative_to(sdk / "include"):
        header_map["inc1/" + str(p.relative_to(sdk / "include"))] = name
    elif p.is_relative_to(root / "runtime"):
        header_map["inc0/" + p.name] = name
(tools / "headers.json").write_text(json.dumps(header_map))
inputs = tools / "link-inputs"
inputs.mkdir(exist_ok=True)
commands = subprocess.check_output(
    ["ninja", "-C", build, "-t", "commands", "atlantis-ps4"], text=True
).splitlines()
host = (root / "runtime/host.c").read_text()
types = (
    "#include <stdint.h>\n"
    + host[host.index("typedef struct") : host.index("#include <strings.h>")]
)
(tools / "types.h").write_text(types)
profile = (gen / "profile.h").read_text()
decl = ["extern const uint32_t engine_entry;"]
for typ, name, body in re.findall(
    r"static const ([\w *]+?) (\w+)\[\] = \{\n(.*?)\n\};", profile, re.S
):
    decl.append(f"extern const {typ} {name}[{len(body.splitlines())}];")
assert len(decl) == 5
(tools / "clean_host.c").write_text(
    host.replace('#include "profile.h"', "\n".join(decl))
)
cmd = shlex.split(
    next(c for c in commands if " -c " in c and c.endswith("/runtime/host.c"))
)
cmd[-1] = str(tools / "clean_host.c")
cmd[cmd.index("-o") + 1] = str(inputs / "host.o")
if "-MF" in cmd:
    cmd[cmd.index("-MF") + 1] = str(tools / "clean_host.d")
if "-MT" in cmd:
    cmd[cmd.index("-MT") + 1] = str(inputs / "host.o")
subprocess.run(cmd, cwd=build, check=True)
private = ["dispatch.o"] + [f"chunk_{i:02}.o" for i in range(64)] + ["profile.o"]
parts = shlex.split(commands[-1])
linker = next(i for i, word in enumerate(parts) if Path(word).name == "ld.lld")
parts = parts[linker + 1 : parts.index("&&", linker + 1)]
dirs = [Path(x[2:]) for x in parts if x.startswith("-L")]
args = []
shared = []
i = 0
while i < len(parts):
    arg = parts[i]
    i += 1
    if arg == "-o":
        i += 1
        continue
    if arg.startswith("-L"):
        continue
    if arg == "libatlantis-ps4-core.a":
        args.extend(private)
        continue
    if arg.endswith("runtime/host.c.obj"):
        args.append("host.o")
        continue
    if arg.startswith("-l"):
        stem = "lib" + arg[2:]
        p = next(
            d / (stem + ext)
            for d in dirs
            for ext in (".so", ".a")
            if (d / (stem + ext)).is_file()
        )
    elif arg.endswith((".obj", ".o", ".a", ".x")):
        p = (build / arg).resolve()
    else:
        args.append(arg)
        continue
    assert "chunk_" not in p.name and "dispatch" not in p.name
    shutil.copyfile(p, inputs / p.name)
    args.append(p.name)
    if p.suffix == ".so":
        shared.append(p.name)
(tools / "link-args.json").write_text(
    json.dumps(dict(args=args, private_objs=private, sdk_libs=shared))
)
ref = tools / "profile-src"
ref.mkdir(exist_ok=True)
(ref / "funcs.h").write_text("")
(ref / "profile.c").write_text(types + profile.replace("static const", "const"))
subprocess.run(
    [
        "node",
        root / "eutherport/browser/compile_unit.cjs",
        ref,
        "profile.c",
        tools / "objects/profile.o",
    ],
    cwd=tools,
    check=True,
)
