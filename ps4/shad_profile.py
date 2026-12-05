"""Install the Atlantis controller and keyboard layout in a shadPS4 profile."""
import argparse
import json
import os
from pathlib import Path
from tempfile import NamedTemporaryFile

title = "ATJV02001"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("user_dir", nargs="?", type=Path, default=Path(
    os.environ.get("XDG_DATA_HOME", Path.home()/".local/share"))/"shadPS4")
args = parser.parse_args()
source = Path(__file__).with_name(title+".ini")

def replace_file(dest, content):
    dest.parent.mkdir(parents=True,exist_ok=True)
    if dest.exists():
        previous = dest.read_bytes()
        if previous == content:
            return
        backup = dest.with_suffix(dest.suffix+".bak")
        if not backup.exists():
            backup.write_bytes(previous)
    with NamedTemporaryFile(dir=dest.parent, delete=False) as tmp:
        tmp.write(content)
    Path(tmp.name).replace(dest)

# shadPS4 reads this switch from its main configuration even on a title launch.
# The shared default.ini remains the template for games without a custom layout.
config = args.user_dir/"config.json"
settings = json.loads(config.read_text()) if config.exists() else {}
settings.setdefault("Input", {})["use_unified_input_config"] = False
replace_file(args.user_dir/"input_config"/source.name,source.read_bytes())
replace_file(config,(json.dumps(settings, indent=2, ensure_ascii=False)+"\n").encode())
print(f"{title} — {args.user_dir}")
