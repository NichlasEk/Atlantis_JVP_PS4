"""Build the private PS4 test package from an extracted Atlantis disc."""
import argparse
import filecmp
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("build_dir", type=Path)
parser.add_argument("--external-data", action="store_true",
                    help="stage game, images and media separately for /data/AtlantisJVP-assets-v1")
args = parser.parse_args()
build = args.build_dir.resolve()
os.environ.setdefault("DOTNET_BUNDLE_EXTRACT_BASE_DIR", str(build/"pkgtool-cache"))
sdk = Path(os.environ.get("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain"))
os.environ["OO_PS4_TOOLCHAIN"] = str(sdk)
tools = sdk / "bin/linux"
pkg = tools / "PkgTool.Core"
content = "IV0000-ATJV02001_00-ATLANTISJVP00001"
data = root / "data"
game = data / "installed/Atlantis"
cache = (build/"CMakeCache.txt").read_text().splitlines()
images = Path(next(line.split("=", 1)[1] for line in cache if line.startswith("gen:PATH=")))
version = "0.10"
variant = "slim" if args.external_data else "local"
destination = build/f"Atlantis-JVP-PS4-{version}-{variant}.pkg"

def run(*cmd, cwd):
    subprocess.run(list(map(str, cmd)), cwd=cwd, check=True)

def disc_files():
    for clip in ("DI_Logo.bik", "AtlantisIntro.bik", "atlantis trailer.bik", "credit_list.bik"):
        if not (game/"Movies"/clip).is_file():
            raise SystemExit(f"Missing disc movie: {clip}")
    for path in game.rglob("*"):
        if path.is_file():
            yield Path("game") / path.relative_to(game), path
    for name in ("lithtech.exe","client.dll","cshell.dll","object.lto","d3d.ren","server.dll","ltmsg.dll","CRes.dll","SRes.dll","clientfx.fxd"):
        yield Path("images") / (name+".img"), images / (name+".img")
    for suffix in ("bin","cue"):
        name = "Atlantis."+suffix
        yield Path("media") / name, data/name

with tempfile.TemporaryDirectory(dir=build, prefix="pkg-") as work:
    app = Path(work)
    def stage(src, target, folder=app):
        path = folder / target
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, path)
    stage(build/"eboot.bin", "eboot.bin")
    stage(Path("/usr/share/fonts/liberation/LiberationSans-Regular.ttf"),"fonts/LiberationSans-Regular.ttf")
    stage(Path("/usr/share/licenses/ttf-liberation/LICENSE"),"fonts/LiberationSans-LICENSE.txt")
    external = build / "AtlantisJVP-assets-v1"
    sources = dict(disc_files())
    if args.external_data and external.exists():
        existing = {p.relative_to(external) for p in external.rglob("*") if p.is_file()}
        if sources.keys() != existing or any(not filecmp.cmp(src, external/p, shallow=False) for p,src in sources.items()):
            raise SystemExit(f"External data differs from this build: {external}")
    else:
        folder = app / "external" if args.external_data else app
        for path, src in sources.items():
            stage(src, path, folder)
        if args.external_data:
            folder.rename(external)
    if args.external_data:
        print(f"External files: {external}", flush=True)
    for name in ("libc.prx","libSceFios2.prx"):
        stage(sdk/"samples/graphics/sce_module"/name, "sce_module/"+name)
    stage(sdk/"samples/SDL2/sce_sys/about/right.sprx", "sce_sys/about/right.sprx")
    stage(root/"ps4/sce_sys/icon0.png", "sce_sys/icon0.png")
    sfo = "sce_sys/param.sfo"
    run(pkg,"sfo_new",sfo,cwd=app)
    for key,kind,length,value in [
        ("APP_TYPE","Integer",4,1),("APP_VER","Utf8",8,version.zfill(5)),("ATTRIBUTE","Integer",4,0),
        ("CATEGORY","Utf8",4,"gd"),("CONTENT_ID","Utf8",48,content),("DOWNLOAD_DATA_SIZE","Integer",4,0),
        ("SYSTEM_VER","Integer",4,0),("TITLE","Utf8",128,"Atlantis - Jakten på väktarens bok"),
        ("TITLE_ID","Utf8",12,"ATJV02001"),("VERSION","Utf8",8,version.zfill(5))]:
        run(pkg,"sfo_setentry",sfo,key,"--type",kind,"--maxsize",length,"--value",value,cwd=app)
    files = sorted(p.relative_to(app) for p in app.rglob("*") if p.is_file())
    run(tools/"create-gp4","-out","project.gp4","--content-id="+content,"--files","eboot.bin",cwd=app)
    tree = ET.parse(app/"project.gp4")
    listing = tree.find("files")
    for entry in list(listing): listing.remove(entry)
    folders = {Path("."):tree.find("rootdir")}
    folders[Path(".")].clear()
    for path in files:
        ET.SubElement(listing,"file",targ_path=path.as_posix(),orig_path=path.as_posix())
        parent = Path(".")
        for part in path.parent.parts:
            child = parent/part
            if child not in folders:
                folders[child] = ET.SubElement(folders[parent],"dir",targ_name=part)
            parent = child
    tree.write(app/"project.gp4",encoding="utf-8",xml_declaration=True)
    run(pkg,"pkg_build","project.gp4",app,cwd=app)
    package = app/(content+".pkg")
    run(pkg,"pkg_validate",package,cwd=app)
    os.replace(package,destination)
print(destination)
