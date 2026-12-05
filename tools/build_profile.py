"""Generate private C units and relocated PE images from the Swedish release."""
import hashlib
import json
import os
from pathlib import Path
import struct
import shutil
import tempfile
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "recompiler"))
os.environ["RECOMP_PURE_DECODER"] = "1"
from lift_x86 import discover_and_lift, load_pe

# All three DLLs prefer 0x10000000. Assign non-overlapping guest ranges.
MODULES = [
    ("lithtech.exe", None, "d5dbaaff2e0c812c8575eaa399f63560a1a43bfbe93df3e605659dea73ae18fd"),
    ("myproj/client.dll", 0x01000000, "3f986945e66324e96cc594ad598b49579a2ba49d2ed4b77f07450530a3c818ec"),
    ("myproj/cshell.dll", 0x02000000, "99935f06a1ca8a6416881c214a0f576b753a0b18b0abe2ba5ed8432f046ad29f"),
    ("myproj/object.lto", 0x03000000, "bf4315ab99366a09b5795a454f4a2a4b83254773af665eb59cc5d91478b1b856"),
    ("d3d.ren", 0x04000000, "2d4831f88654120e8306e78b98e1aa4657d3afd4915afe833ce66847cd639fc5"),
    ("server.dll", 0x06000000, "8aa4d864304dd302168e21ff6a3f5cfa402dbaaf3cde07adf3b23fadf6acbde6"),
    ("ltmsg.dll", 0x06100000, "279a1195ab54c49604940bc6bceee1656361b67ac2727f2bef000bad5eb1ec3d"),
    ("myproj/CRes.dll", 0x06200000, "68e39e2828a38fb7ffac54e95758d45b35b2a9dd60aad7586ae1aa078043c842"),
    ("myproj/SRes.dll", 0x06300000, "12c805321ff78452356cdfd60b6690e664e73467c26acd79b6c19641a054addd"),
    ("myproj/clientfx.fxd", 0x06400000, "adb43dbbc6810afc7b8309ad5fd3318069a93938d0d20a5ae5e4f3f3f893be93"),
]


def generate(out):
    out.mkdir(parents=True, exist_ok=True)
    # Give the engine a writable installation while preserving the disc extraction.
    play = ROOT / "data/play"
    if not play.exists():
        with tempfile.TemporaryDirectory(dir=play.parent) as tmp:
            tree = Path(tmp) / "Atlantis"
            shutil.copytree(ROOT / "data/installed/Atlantis", tree)
            if not play.exists():
                tree.rename(play)
    generate_from(ROOT / "data/installed/Atlantis", out)


def generate_from(game, out, progress=None):
    specs = []
    ranges = []
    modules, imports, shells, symbols = [], [], [], []
    for index, (name, base, expected) in enumerate(MODULES):
        if progress:
            progress("module", index, len(MODULES), name)
        path = game / name
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError(f"Unknown module: {name}")
        specs.append((path, base))
        pe = load_pe(path, base)
        start, end = pe["base"], pe["base"] + pe["size"]
        if end > 0x08000000 or any(start < high and end > low for low, high in ranges):
            raise ValueError(f"{name} overlaps another module or the guest heap")
        ranges.append((start, end))
        image = bytearray(pe["image"])
        for slot, symbol in sorted(pe["iat"].items()):
            struct.pack_into("<I", image, slot - pe["base"], 0xf0000000 + 4 * len(imports))
            imports.append(json.dumps(symbol))
        image_name = path.name + ".img"
        (out / image_name).write_bytes(image)
        modules.append(f'{{"{image_name}", "{path.name}", {pe["base"]}u, {pe["size"]}u, {pe["entry"]}u}}')
        for symbol, address in sorted(pe["named_exports"].items()):
            symbols.append(f'{{{pe["base"]}u, {json.dumps(symbol)}, {address}u}}')
        exports = pe["named_exports"]
        if base is None:
            entry = pe["entry"]
        elif path.name in ("client.dll", "cshell.dll", "object.lto"):
            prefix = "GetServerShell" if name.endswith(".lto") else "GetClientShell"
            shells.append(f'{{"{path.name}", {exports[prefix + "Version"]}u, '
                          f'{exports[prefix + "Functions"]}u, {pe["base"]}u, {pe["size"]}u}}')
    discover_and_lift(specs, out, 64, progress=progress)
    with (out / "profile.h").open("w") as header:
        print(f"static const uint32_t engine_entry = {entry}u;", file=header)
        for decl, items in [("Module modules", modules), ("Shell shells", shells), ("Export exports", symbols),
                            ("char *const imports", imports)]:
            print("static const " + decl + "[] = {", ",\n".join(items), "};", sep="\n", file=header)


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
