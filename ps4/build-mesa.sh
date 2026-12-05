#!/bin/sh
set -eu
dest=${1:?pass the build directory for Mesa}
sdk=${OO_PS4_TOOLCHAIN:-/opt/openorbis/OpenOrbis/PS4Toolchain}
patch_file=$(realpath "$(dirname "$0")/mesa-rgba-filter.patch")
mkdir -p "$dest"
cd "$dest"
archive=MesaLib-6.5.3.tar.gz
if [ ! -f "$archive" ]; then
    curl -fLSs "https://archive.mesa3d.org/older-versions/6.x/$archive" -o "$archive.part"
    mv "$archive.part" "$archive"
fi
echo "4818e4bad10155dcf0507c5290aec38e21aa029a260fd272754baddf23a06caf  $archive" | sha256sum -c -
if [ ! -f Mesa-6.5.3/Makefile ]; then tar xf "$archive"; fi
# Refresh this one source from the verified archive so amended patches rebuild.
tar xf "$archive" Mesa-6.5.3/src/mesa/swrast/s_triangle.c
cd Mesa-6.5.3
patch -p1 < "$patch_file"
ln -sf linux-osmesa configs/current
mkdir -p lib
make -C src/mesa MKDEP=true -j"${JOBS:-4}" ../../lib/libOSMesa.a \
    CC="clang --target=x86_64-pc-freebsd12-elf --sysroot=$sdk -isystem $sdk/include" \
    CFLAGS="-std=gnu99 -Wno-error=implicit-function-declaration -O2 -march=btver2 -fPIC -fcommon -fno-strict-aliasing" \
    OSMESA_LIB_NAME=libOSMesa.a OSMESA_LIB_DEPS= MKLIB_OPTIONS=-static
