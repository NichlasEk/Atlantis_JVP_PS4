"""Entry point inside the player's browser WASI filesystem."""
import json
import os
import sys
from pathlib import Path
work = Path(sys.argv[1])
sys.path.insert(0,str(work))
os.environ['RECOMP_PURE_DECODER']='1'
from build_profile import generate_from
out = work/'out'
out.mkdir(exist_ok=True)
def report(stage, done, total, module):
    print("@atlantis " + json.dumps([stage, done, total, module]), flush=True)

generate_from(work/'game', out, progress=report)
(out/'profile.c').write_text((work/'types.h').read_text() + (out/'profile.h').read_text().replace('static const','const'))
