"""Generate offsets and hashes only; verify every cabinet entry against the installation."""

import hashlib
import json
from pathlib import Path
import struct
import sys
import zlib

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tools"))
from prepare_disc import extent, read_extent, movie_files, IMAGE_SHA256

out = root / "build/eutherport/tools"
disc = root / "data/Atlantis.bin"
U = lambda b, o: struct.unpack_from("<I", b, o)[0]
with disc.open("rb") as f:
    pvd = b"".join(read_extent(f, 16, 2048))
    directory = b"".join(read_extent(f, *extent(pvd[156:])))
    cabs = {}
    i = 0
    while i < len(directory):
        n = directory[i]
        if not n:
            i = (i // 2048 + 1) * 2048
            continue
        r = directory[i : i + n]
        i += n
        cabs[r[33 : 33 + r[32]].split(b";")[0].decode("ascii")] = extent(r)
    hdr = b"".join(read_extent(f, *cabs["DATA1.HDR"]))
    cabinets = {v: b"".join(read_extent(f, *cabs[f"DATA{v}.CAB"])) for v in (1, 2)}
    movies = movie_files(f)
base = U(hdr, 12)
table = base + U(hdr, base + 12)
desc = table + U(hdr, base + 44)
records = {}
for i in range(U(hdr, base + 40)):
    d = desc + i * 87
    flags, size, stored, offset = struct.unpack_from("<HQQQ", hdr, d)
    vol = struct.unpack_from("<H", hdr, d + 85)[0]
    if flags & 11 or not offset or vol not in cabinets:
        continue
    records.setdefault(hdr[d + 26 : d + 42], []).append(
        (vol, offset, stored if flags & 4 else size, flags & 4)
    )
files = {}
game = root / "data/installed/Atlantis"
for path in sorted(game.rglob("*")):
    if not path.is_file():
        continue
    rel = path.relative_to(game).as_posix()
    data = path.read_bytes()
    item = {"size": len(data), "sha": hashlib.sha256(data).hexdigest()}
    if rel.startswith("Movies/"):
        item.update(sector=movies[path.name][0], offset=0, stored=len(data))
    elif not data:
        item.update(sector=0, offset=0, stored=0)
    else:
        for vol, offset, stored, compressed in records.get(
            hashlib.md5(data).digest(), []
        ):
            raw = cabinets[vol][offset : offset + stored]
            if compressed:
                result = bytearray()
                j = 0
                while j < len(raw):
                    n = struct.unpack_from("<H", raw, j)[0]
                    j += 2
                    result.extend(zlib.decompress(raw[j : j + n] + b"\0", -15))
                    j += n
            else:
                result = raw
            if result == data:
                item.update(
                    sector=cabs[f"DATA{vol}.CAB"][0],
                    offset=offset,
                    stored=stored,
                    compressed=bool(compressed),
                )
                break
        else:
            raise ValueError(f"No verified cabinet extent for {rel}")
    files["game/" + rel] = item
cache = (root / "build/ps4/CMakeCache.txt").read_text().splitlines()
gen = Path(
    next(line.split("=", 1)[1] for line in cache if line.startswith("gen:PATH="))
)
from build_profile import MODULES

for name, base, sha in MODULES:
    p = gen / (Path(name).name + ".img")
    files["images/" + p.name] = {
        "size": p.stat().st_size,
        "sha": hashlib.sha256(p.read_bytes()).hexdigest(),
    }
for p in (disc, root / "data/Atlantis.cue"):
    files["media/" + p.name] = {
        "size": p.stat().st_size,
        "sha": hashlib.file_digest(p.open("rb"), "sha256").hexdigest(),
    }
assert files["media/Atlantis.bin"]["sha"] == IMAGE_SHA256
(out / "media.json").write_text(json.dumps(files, separators=(",", ":")))
(out / "allowed.tsv").write_text(
    "".join(f"{r['size']} {r['sha']} {p}\n" for p, r in files.items())
)
print("Verified", len(files), "asset descriptors")
