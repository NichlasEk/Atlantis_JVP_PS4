#!/bin/sh
set -eu
dest=${1:?pass the build directory}
sdk=${OO_PS4_TOOLCHAIN:-/opt/openorbis/OpenOrbis/PS4Toolchain}
revision=7774cf3e7d04448c44d569c50d1f9a4532a2efe7
video_patch=$(realpath "$(dirname "$0")/sdl-video.patch")
mkdir -p "$dest"
cd "$dest"
if [ ! -f sdl-ps4.tar.gz ]; then
    curl -fLSs "https://codeload.github.com/OpenOrbis/SDL-PS4/tar.gz/$revision" -o sdl-ps4.tar.gz.part
    mv sdl-ps4.tar.gz.part sdl-ps4.tar.gz
fi
echo '03d45c37ca94ef66e7123b818ba1475b55db299e25e42591f3a66444f1f44260  sdl-ps4.tar.gz' | sha256sum -c -
source_dir="SDL-PS4-$revision"
if [ ! -f "$source_dir/src/audio/ps4/SDL_ps4audio.c" ]; then tar xf sdl-ps4.tar.gz; fi
python3 - "$source_dir" <<'PY'
from pathlib import Path
import sys
driver = (Path(sys.argv[1])/"src/audio/ps4/SDL_ps4audio.c").read_text()
# PlayDevice submits and paces the queue. An additional drain on every
# callback leaves the output empty while SDL mixes the next block.
start = driver.index("static void PS4AUDIO_WaitDevice")
end = driver.index("}", start)
assert "sceAudioOutOutput(this->hidden->h_aout, NULL);" in driver[start:end]
driver = driver[:start] + "static void PS4AUDIO_WaitDevice(_THIS) { (void)this; " + driver[end:]
driver = driver.replace('"../../SDL_internal.h"', '"SDL_internal.h"')
driver = driver.replace("<audioout.h>", "<orbis/AudioOut.h>").replace("<user_service.h>", "<orbis/UserService.h>")
driver = driver.replace("SCE_AUDIO_OUT_", "ORBIS_AUDIO_OUT_").replace("SCE_USER_SERVICE_", "ORBIS_USER_SERVICE_")
driver = driver.replace("p_fmt = 0, p_attr = 0", "p_fmt = 0")
driver = driver.replace("((p_fmt&255) | ((p_attr&15) << ORBIS_AUDIO_OUT_PARAM_ATTR_SHIFT))", "p_fmt")
Path("SDL_ps4audio.c").write_text(driver)
PY
clang --target=x86_64-pc-freebsd12-elf -fPIC -O2 -D__PS4__ -D__ORBIS__ \
    --sysroot="$sdk" -isystem "$sdk/include" -I"$source_dir/include" -I"$source_dir/src" \
    -I"$source_dir/src/audio/ps4" -c SDL_ps4audio.c -o SDL_ps4audio.c.o
# Refresh the two pinned driver sources before reapplying local changes.
tar xf sdl-ps4.tar.gz "$source_dir/src/video/ps4/SDL_ps4video.c" "$source_dir/src/video/ps4/SDL_ps4video.h"
patch -d "$source_dir" -p1 < "$video_patch"
clang --target=x86_64-pc-freebsd12-elf -fPIC -O2 -D__PS4__ -D__ORBIS__ \
    --sysroot="$sdk" -isystem "$sdk/include" -I"$source_dir/include" -I"$source_dir/src" \
    -c "$source_dir/src/video/ps4/SDL_ps4video.c" -o SDL_ps4video.c.o
cp "$sdk/lib/libSDL2.a" libSDL2-atlantis.tmp.a
llvm-ar r libSDL2-atlantis.tmp.a SDL_ps4audio.c.o SDL_ps4video.c.o
mv libSDL2-atlantis.tmp.a libSDL2-atlantis.a
