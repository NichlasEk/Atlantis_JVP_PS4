#!/usr/bin/env python3
"""Extract the installed game from the verified Swedish BIN/CUE into data/."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
IMAGE_SHA256 = "7f1fec912157c2f22c70a83557c246eea50f22965d68b909ead15f4169b2107d"
CAB_FILES = {"DATA1.CAB", "DATA1.HDR", "DATA2.CAB"}


def read_extent(image, sector, size):
    image.seek(sector * 2352)
    while size:
        count = min((size + 2047) // 2048, 256)
        raw = image.read(count * 2352)
        if len(raw) != count * 2352:
            raise ValueError("Unexpected end of data track")
        for start in range(0, len(raw), 2352):
            length = min(size, 2048)
            yield raw[start + 16:start + 16 + length]
            size -= length


def extent(record):
    return int.from_bytes(record[2:6], "little"), int.from_bytes(record[10:14], "little")


def copy_cabinets(image, dest):
    pvd = b"".join(read_extent(image, 16, 2048))
    if pvd[:7] != b"\x01CD001\x01":
        raise ValueError("Expected an ISO9660 primary volume")
    directory = b"".join(read_extent(image, *extent(pvd[156:])))
    pos = 0
    found = set()
    while pos < len(directory):
        length = directory[pos]
        if not length:
            pos = (pos // 2048 + 1) * 2048
            continue
        record = directory[pos:pos + length]
        pos += length
        name = record[33:33 + record[32]].partition(b";")[0].decode("ascii")
        if name in CAB_FILES:
            with (dest / name.lower()).open("wb") as out:
                out.writelines(read_extent(image, *extent(record)))
            found.add(name)
    if found != CAB_FILES:
        raise ValueError(f"Missing cabinet files: {CAB_FILES - found}")


def movie_files(image):
    svd = b"".join(read_extent(image, 17, 2048))
    if svd[:7] != b"\x02CD001\x01" or svd[88:91] != b"%/E":
        raise ValueError("Expected the Joliet directory of the Swedish CD")
    def entries(root):
        data = b"".join(read_extent(image, *extent(root)))
        pos = 0
        while pos < len(data):
            size = data[pos]
            if not size:
                pos = (pos // 2048 + 1) * 2048
                continue
            r = data[pos:pos+size]
            pos += size
            if r[32] > 1:
                yield r[33:33+r[32]].decode("utf-16be").split(";")[0], r
    movies = next(r for n, r in entries(svd[156:]) if n == "Movies")
    return {n: extent(r) for n, r in entries(movies) if n.lower().endswith(".bik")}


def copy_movies(image, folder):
    folder.mkdir()
    for name, location in movie_files(image).items():
        with (folder / name).open("wb") as stream:
            stream.writelines(read_extent(image, *location))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cue", type=Path, nargs="?", default=ROOT / "data/Atlantis.cue")
    parser.add_argument("--unshield", default="unshield")
    parser.add_argument("--movies-only", action="store_true", help="Add CD movies to an existing extraction")
    args = parser.parse_args()
    tool = shutil.which(args.unshield)
    if not tool and not args.movies_only:
        parser.error("Install unshield or pass --unshield /path/to/unshield")
    cue = args.cue.read_text(encoding="utf-8-sig")
    match = re.search(r'^\s*FILE\s+"([^"]+)"\s+BINARY\s*$', cue, re.M | re.I)
    tracks = re.findall(r"^\s*TRACK\s+(\d+)\s+(\S+)", cue, re.M | re.I)
    expected = [("01", "MODE1/2352")] + [(f"{i:02}", "AUDIO") for i in range(2, 15)]
    if not match or tracks != expected:
        parser.error("Expected the Swedish single-BIN disc with 14 tracks")
    data = ROOT / "data"
    data.mkdir(exist_ok=True)
    target = data / "installed"
    if target.exists() and not args.movies_only:
        parser.error(f"Output directory already exists: {target}")
    with (args.cue.parent / match[1]).open("rb") as image, tempfile.TemporaryDirectory(dir=data) as temp:
        if hashlib.file_digest(image, "sha256").hexdigest() != IMAGE_SHA256:
            parser.error("Unknown BIN checksum")
        work = Path(temp)
        if args.movies_only:
            for parent in (target / "Atlantis", data / "play"):
                if parent.is_dir() and not (parent / "Movies").exists():
                    copy_movies(image, work / "Movies")
                    (work / "Movies").rename(parent / "Movies")
            return
        copy_cabinets(image, work)
        subprocess.run([tool, "-d", str(work / "installed"), "x", str(work / "data1.cab")],
                       check=True, stdout=subprocess.DEVNULL)
        copy_movies(image, work / "installed/Atlantis/Movies")
        os.rename(work / "installed", target)
    print(f"Extracted InstallShield file groups to {target}")


if __name__ == "__main__":
    main()
