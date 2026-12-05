#!/bin/bash
set -eu
pkg=$(realpath "${1:?ange paketets sökväg}")
out=$(realpath -m "${2:?ange en ny katalog}")
mkdir "$out"
export DOTNET_BUNDLE_EXTRACT_BASE_DIR="${DOTNET_BUNDLE_EXTRACT_BASE_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/atlantis/pkgtool}"
tool="${OO_PS4_TOOLCHAIN:-/opt/openorbis/OpenOrbis/PS4Toolchain}/bin/linux/PkgTool.Core"
"$tool" pkg_extract --passcode 00000000000000000000000000000000 "$pkg" "$out"
entries=$("$tool" pkg_listentries "$pkg")
for pair in 'PARAM_SFO param.sfo' 'ICON0_PNG icon0.png'; do
    read -r entry file <<<"$pair"
    idx=$(awk -v name="$entry" '$NF==name {print $4}' <<<"$entries")
    "$tool" pkg_extractentry "$pkg" "$idx" "$out/uroot/sce_sys/$file"
done
