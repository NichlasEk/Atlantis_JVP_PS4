"""Generate verified browser-Clang objects for the private reference package."""

import concurrent.futures
import hashlib
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
tools = root / "build/eutherport/tools"
gen = Path(sys.argv[1]).resolve()


def compile_one(src):
    dst = tools / "objects" / src.with_suffix(".o").name
    subprocess.run(
        ["node", root / "eutherport/browser/compile_unit.cjs", gen, src.name, dst],
        cwd=tools,
        check=True,
    )
    data = dst.read_bytes()
    print(dst.name, flush=True)
    return f"{dst.name} {len(data)} {hashlib.sha256(data).hexdigest()}\n"


with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
    (tools / "objects.tsv").write_text(
        "".join(pool.map(compile_one, sorted(gen.glob("*.c"))))
    )
