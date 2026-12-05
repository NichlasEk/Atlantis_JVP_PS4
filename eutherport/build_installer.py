#!/usr/bin/env python3
"""Build and package the clean EutherPort Atlantis PS4 installer from a locally verified Swedish disc."""

import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import xml.etree.ElementTree as ET
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "build/eutherport/tools"
OUT = ROOT / "build/eutherport"
APP = OUT / "installer-files"
BUILD_ASSETS = APP / "build"


def make_tar_gz(members: dict[str, Path], dest: Path):
    buf = io.BytesIO()
    dirs = set()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for arcname, src in sorted(members.items()):
            for parent in reversed(Path(arcname).parents):
                if parent == Path(".") or parent in dirs:
                    continue
                ti = tarfile.TarInfo(parent.as_posix())
                ti.type = tarfile.DIRTYPE
                tf.addfile(ti)
                dirs.add(parent)
            tf.add(src, arcname=arcname, recursive=False)
    dest.write_bytes(gzip.compress(buf.getvalue(), compresslevel=5, mtime=0))


def gzip_file(src: Path, dest: Path):
    dest.write_bytes(gzip.compress(src.read_bytes(), compresslevel=5, mtime=0))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "provisioner",
        type=Path,
        default=ROOT.parent / "EutherPort/PS4/OrbisRecompProvisioner",
        nargs="?",
    )
    ap.add_argument(
        "--prepared", action="store_true", help="reuse the checked reference inputs"
    )
    args = ap.parse_args()
    ep = args.provisioner.resolve(strict=True)
    sdk = Path(
        os.environ.get("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain")
    )
    os.environ["OO_PS4_TOOLCHAIN"] = str(sdk)
    os.environ.setdefault("DOTNET_BUNDLE_EXTRACT_BASE_DIR", str(OUT / "dotnet-cache"))
    pkg_tool = sdk / "bin/linux/PkgTool.Core"

    OUT.mkdir(parents=True, exist_ok=True)

    # 1. Build reference game PKG from WASM-linked eboot.bin & strip eboot.bin -> game.recipe
    fixture_eboot = TOOLS / "fixture/eboot.bin"
    recipe_path = TOOLS / "fixture/game.recipe"
    if not args.prepared:
        browser = ROOT / "eutherport/browser"
        for script in ("prepare.py", "media_recipe.py"):
            subprocess.run([sys.executable, browser / script], check=True)
        cache = (ROOT / "build/ps4/CMakeCache.txt").read_text().splitlines()
        gen = Path(
            next(
                line.split("=", 1)[1] for line in cache if line.startswith("gen:PATH=")
            )
        )
        subprocess.run([sys.executable, browser / "compile.py", gen], check=True)
        subprocess.run(["node", browser / "link_game.cjs"], cwd=TOOLS, check=True)
        ref = OUT / "reference"
        ref.mkdir(exist_ok=True)
        shutil.copyfile(ROOT / "build/ps4/CMakeCache.txt", ref / "CMakeCache.txt")
        if not (ref / "eboot.bin").exists():
            (ref / "eboot.bin").symlink_to(fixture_eboot)
        subprocess.run(
            [sys.executable, ROOT / "ps4/package.py", ref, "--external-data"],
            check=True,
        )
        subprocess.run(
            [
                sys.executable,
                ROOT / "eutherport/package_recipe.py",
                ref / "Atlantis-JVP-PS4-0.12-slim.pkg",
                fixture_eboot,
                recipe_path,
            ],
            check=True,
        )

    # 2. Build PS4 installer eboot.bin + host binary for automated verification
    subprocess.run(
        [
            "cmake",
            "-S",
            str(ROOT / "eutherport/installer"),
            "-B",
            str(OUT / "ps4"),
            "-G",
            "Ninja",
            f"-DEUTHERPORT_ROOT={ep}",
            f"-DCMAKE_TOOLCHAIN_FILE={ep}/cmake/OrbisToolchain.cmake",
            "-DCMAKE_BUILD_TYPE=Release",
        ],
        check=True,
    )
    subprocess.run(
        ["cmake", "--build", str(OUT / "ps4"), "--target", "atlantis_installer", "-j8"],
        check=True,
    )

    subprocess.run(
        [
            "cmake",
            "-S",
            str(ROOT / "eutherport/installer"),
            "-B",
            str(OUT / "host"),
            "-G",
            "Ninja",
            f"-DEUTHERPORT_ROOT={ep}",
            "-DCMAKE_BUILD_TYPE=Release",
        ],
        check=True,
    )
    subprocess.run(
        [
            "cmake",
            "--build",
            str(OUT / "host"),
            "--target",
            "atlantis_installer",
            "-j8",
        ],
        check=True,
    )

    # 3. Stage app0 directory (ZERO copyrighted game code or assets!)
    if APP.exists():
        shutil.rmtree(APP)
    (APP / "sce_sys/about").mkdir(parents=True)
    (APP / "sce_module").mkdir(parents=True)
    BUILD_ASSETS.mkdir(parents=True)

    ps4_app = OUT / "ps4/app"
    hello = sdk / "samples/hello_world"
    shutil.copyfile(ps4_app / "eboot.bin", APP / "eboot.bin")
    for prx in ("libc.prx", "libSceFios2.prx"):
        src_prx = ps4_app / "sce_module" / prx
        if not src_prx.exists():
            src_prx = hello / "sce_module" / prx
        shutil.copyfile(src_prx, APP / "sce_module" / prx)
    shutil.copyfile(
        hello / "sce_sys/about/right.sprx", APP / "sce_sys/about/right.sprx"
    )

    # Original Atlantis EutherPort artwork
    with Image.open(ROOT / "eutherport/assets/icon0.png") as cover:
        resized = cover.convert("RGB").resize((512, 512), Image.Resampling.LANCZOS)
        resized.save(APP / "sce_sys/icon0.png")
    shutil.copyfile(ROOT / "eutherport/assets/art.png", APP / "art.png")
    with Image.open(ROOT / "eutherport/assets/bg.jpg") as art:
        frame = art.convert("RGB").resize((1280, 720), Image.Resampling.LANCZOS)
        ink = ImageDraw.Draw(frame)
        fonts = Path("/usr/share/fonts/liberation")
        for y, title, size, family in [
            (55, "E U T H E R P O R T", 19, "Sans"),
            (85, "Atlantis", 85, "Serif"),
            (184, "Jakten på väktarens bok", 24, "Serif"),
        ]:
            ink.text(
                (65, y),
                title,
                font=ImageFont.truetype(
                    str(fonts / f"Liberation{family}-Regular.ttf"), size
                ),
                fill="#ffeac1",
                stroke_width=1,
                stroke_fill="#082532",
            )
        (APP / "sea.bgra").write_bytes(frame.convert("RGBA").tobytes("raw", "BGRA"))
    shutil.copyfile(ROOT / "eutherport/assets/pic1.png", APP / "sce_sys/pic1.png")
    shutil.copyfile(ROOT / "eutherport/assets/bg.jpg", APP / "bg.jpg")

    # Original Sounding Line music (.mod for PS4 + .ogg for PC browser)
    shutil.copyfile(
        ROOT / "eutherport/assets/sounding-line.mod", APP / "sounding-line.mod"
    )
    shutil.copyfile(ROOT / "eutherport/assets/music.ogg", APP / "music.ogg")

    # Browser UI + stripped game.recipe
    shutil.copyfile(ROOT / "eutherport/installer/site.html", APP / "site.html")
    shutil.copyfile(recipe_path, APP / "game.recipe")

    # Browser toolchain assets into app/build/
    headers = {
        k: Path(v) for k, v in json.loads((TOOLS / "headers.json").read_text()).items()
    }
    make_tar_gz(headers, BUILD_ASSETS / "headers.tar.gz")

    link_meta = json.loads((TOOLS / "link-args.json").read_text())
    link_dir = TOOLS / "link-inputs"
    link_members = {
        n: link_dir / n for n in link_meta["args"] if (link_dir / n).is_file()
    }
    if set(link_members) & set(link_meta["private_objs"]):
        raise ValueError("Private link input")
    for name in link_members:
        if name.startswith("chunk_") or name == "dispatch.o":
            raise ValueError(f"Private object leaked into link.tar.gz: {name}")
    make_tar_gz(link_members, BUILD_ASSETS / "link.tar.gz")

    tools_members = {
        "types.h": TOOLS / "types.h",
        "build_profile.py": ROOT / "tools/build_profile.py",
        "translate.py": ROOT / "eutherport/browser/translate.py",
        "lift_x86.py": ROOT / "recompiler/lift_x86.py",
        "x86_decode.py": ROOT / "recompiler/x86_decode.py",
    }
    make_tar_gz(tools_members, BUILD_ASSETS / "tools.tar.gz")

    (BUILD_ASSETS / "pipeline.json.gz").write_bytes(
        gzip.compress(
            json.dumps(
                {"args": link_meta["args"], "sdk_libs": link_meta["sdk_libs"]},
                separators=(",", ":"),
            ).encode(),
            compresslevel=5,
            mtime=0,
        )
    )

    for wasm_name in ("clang", "lld", "memfs", "python.wasm", "create-fself.wasm"):
        gzip_file(TOOLS / wasm_name, BUILD_ASSETS / (wasm_name + ".gz"))

    for js_name in ("shared.js", "fself.js"):
        shutil.copyfile(TOOLS / js_name, BUILD_ASSETS / js_name)
    # The shared WASI adapter normally buffers stdout until translation exits.
    # Expose complete lines to the worker while retaining its diagnostics.
    adapter = (TOOLS / "translator.js").read_text()
    signature = "async function translateElf(elfBytes, filesMap, pythonWasmModule)"
    stdout = "ConsoleStdout.lineBuffered((s) => logs.push(s))"
    if adapter.count(signature) != 1 or adapter.count(stdout) != 2:
        raise ValueError("Unexpected WASI translator stdout adapter")
    adapter = adapter.replace(signature, signature[:-1] + ", onLine)")
    adapter = adapter.replace(stdout, "ConsoleStdout.lineBuffered(s => { logs.push(s); if (onLine) onLine(s); })", 1)
    (BUILD_ASSETS / "translator.js").write_text(adapter)
    for name in ("worker.js", "site.css", "hash.js", "media.js", "ui.js"):
        shutil.copyfile(ROOT / "eutherport/installer" / name, BUILD_ASSETS / name)
    for name in ("media.json", "allowed.tsv"):
        shutil.copyfile(TOOLS / name, BUILD_ASSETS / name)
    expected = []
    for name in link_meta["private_objs"]:
        data = (TOOLS / "objects" / name).read_bytes()
        expected.append(f"{name} {len(data)} {hashlib.sha256(data).hexdigest()}\n")
    (BUILD_ASSETS / "objects.tsv").write_text("".join(expected))
    shutil.copyfile(TOOLS / "fixture/executable.tsv", BUILD_ASSETS / "executable.tsv")

    shutil.copytree(ROOT / "eutherport/notices", APP / "notices")

    # 4. Build param.sfo, GP4, and installer PKG
    cid = "IV0000-EPRT02001_00-ATLANTISINST0001"
    sfo = "sce_sys/param.sfo"

    def run_app(*cmd):
        subprocess.run(cmd, cwd=APP, check=True)

    run_app(str(pkg_tool), "sfo_new", sfo)
    for key, val in dict(
        APP_TYPE=1,
        ATTRIBUTE=0,
        DOWNLOAD_DATA_SIZE=0,
        SYSTEM_VER=0,
        APP_VER="00.02",
        VERSION="00.02",
        CATEGORY="gd",
        CONTENT_ID=cid,
        TITLE_ID="EPRT02001",
        TITLE="EutherPort Atlantis Installer",
    ).items():
        is_int = isinstance(val, int)
        maxsz = (
            4
            if is_int
            else dict(CONTENT_ID=48, TITLE_ID=12, TITLE=128, CATEGORY=4).get(key, 8)
        )
        run_app(
            str(pkg_tool),
            "sfo_setentry",
            sfo,
            key,
            "--type",
            "Integer" if is_int else "Utf8",
            "--maxsize",
            str(maxsz),
            "--value",
            str(val),
        )

    all_files = sorted(
        p.relative_to(APP).as_posix() for p in APP.rglob("*") if p.is_file()
    )
    run_app(
        str(sdk / "bin/linux/create-gp4"),
        "-out",
        "installer.gp4",
        f"--content-id={cid}",
        "--files",
        " ".join(all_files),
    )
    gp4 = APP / "installer.gp4"
    tree = ET.parse(gp4)
    rootdir = tree.getroot().find("rootdir")
    rootdir.clear()
    for fn in all_files:
        cur = rootdir
        for part in Path(fn).parts[:-1]:
            child = next((e for e in cur if e.get("targ_name") == part), None)
            if child is None:
                child = ET.SubElement(cur, "dir", targ_name=part)
            cur = child
    ET.indent(tree)
    tree.write(gp4, encoding="utf-8", xml_declaration=True)

    run_app(str(pkg_tool), "pkg_build", "installer.gp4", str(OUT))
    pkg = OUT / f"{cid}.pkg"
    subprocess.run([str(pkg_tool), "pkg_validate", str(pkg)], check=True)
    destination = OUT / "Atlantis-EutherPort-Installer-0.02.pkg"
    pkg.replace(destination)
    pkg = destination
    print(
        f"\nSUCCESS: Built & validated {pkg} ({pkg.stat().st_size / (1024 * 1024):.1f} MB)"
    )
    print(f"SHA-256: {hashlib.sha256(pkg.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
