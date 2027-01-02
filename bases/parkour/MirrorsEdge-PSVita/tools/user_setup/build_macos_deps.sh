#!/usr/bin/env bash
# Build the arm64 player dependencies outside the checkout. Use a fresh directory.
set -euo pipefail
test "$(uname -sm)" = "Darwin arm64"
mkdir "${1:?pass a new build directory}"
cd "$1"
prefix="$PWD/prefix"
mkdir -p "$prefix"/{bin,include,lib,notices}
export MACOSX_DEPLOYMENT_TARGET=13.0
export CFLAGS="-O2 -mmacosx-version-min=13.0 -arch arm64" LDFLAGS="-mmacosx-version-min=13.0"
jobs=${JOBS:-6}

fetch_source() {
    curl -fsSL --retry 2 -o "$1.tar" "$2"
    echo "$3  $1.tar" | shasum -a 256 -c -
    mkdir "$1"
    tar xf "$1.tar" -C "$1" --strip-components=1
    printf '%s\n%s\nSHA-256 %s\n\n' "$1" "$2" "$3" >> "$prefix/notices/Sources.txt"
}

cat > "$prefix/notices/Sources.txt" <<'NOTICE'
FFmpeg 7.1.2 and x264 b35605ace3ddf7c1a5d67a2eb553f034aef41d55
are built from unmodified sources with GPL support enabled (GPL v2 or later).
FFmpeg and ffprobe link statically with x264. See FFmpeg-GPLv2.txt and x264.txt.
The matching source archives and their SHA-256 digests follow.
Build instructions are in tools/user_setup/build_macos_deps.sh.
pkgconf is used only during compilation.

NOTICE
fetch_source ffmpeg https://ffmpeg.org/releases/ffmpeg-7.1.2.tar.xz \
    089bc60fb59d6aecc5d994ff530fd0dcb3ee39aa55867849a2bbc4e555f9c304
fetch_source x264 https://codeload.github.com/mirror/x264/tar.gz/b35605ace3ddf7c1a5d67a2eb553f034aef41d55 \
    cd71a7515b0e9a012e1ac9b1f8415bebcaf6fc97d4db32286642ac4c0fbe24f9
fetch_source lzo https://www.oberhumer.com/opensource/lzo/download/lzo-2.10.tar.gz \
    c0f892943208266f9b6543b3ae308fab6284c5c90e627931446fb49b4221a072
fetch_source lz4 https://codeload.github.com/lz4/lz4/tar.gz/refs/tags/v1.10.0 \
    537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b
fetch_source zstd https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7 \
    37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3
fetch_source pkgconf https://distfiles.ariadne.space/pkgconf/pkgconf-2.3.0.tar.xz \
    3a9080ac51d03615e7c1910a0a2a8df08424892b5f13b0628a204d3fcce0ea8b

cp ffmpeg/COPYING.GPLv2 "$prefix/notices/FFmpeg-GPLv2.txt"
cp x264/COPYING "$prefix/notices/x264.txt"
cp lzo/COPYING "$prefix/notices/lzo.txt"
cp lz4/lib/LICENSE "$prefix/notices/lz4.txt"
cp zstd/LICENSE "$prefix/notices/zstd.txt"
for lib in tcl tk; do
    curl -fsSL --retry 2 "https://raw.githubusercontent.com/tcltk/$lib/core-9-0-3/license.terms" -o "$prefix/notices/$lib.txt"
done
(cd "$prefix/notices" && shasum -a 256 -c - <<'SUMS'
c0a69a2bfd757361ec7e6143973b103c90409316b49e9c88db26ad6388e79f16  tcl.txt
2cde822b93ca16ae535c954b7dfe658b4ad10df2a193628d1b358f1765e8b198  tk.txt
SUMS
)

(cd lzo && ./configure --prefix="$prefix" --enable-shared --enable-static --disable-dependency-tracking &&
    make -j"$jobs" && make install)
make -C lz4/lib -j"$jobs" liblz4.a
make -C zstd/lib -j"$jobs" libzstd.a
cp lz4/lib/liblz4.a zstd/lib/libzstd.a "$prefix/lib/"
cp lz4/lib/*.h zstd/lib/*.h "$prefix/include/"

export PATH="$prefix/bin:$PATH" PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
export PKG_CONFIG_ALLOW_SYSTEM_CFLAGS=1 PKG_CONFIG_ALLOW_SYSTEM_LIBS=1
export CFLAGS="-O3 -mmacosx-version-min=13.0"
(cd pkgconf && ./configure --prefix="$prefix" --disable-shared && make -j"$jobs" && make install)
ln -sf pkgconf "$prefix/bin/pkg-config"
(cd x264 && ./configure --prefix="$prefix" --enable-static --disable-cli --disable-opencl \
    --bit-depth=8 --chroma-format=420 && make -j"$jobs" && make install)
cd ffmpeg
./configure --prefix=/usr --disable-everything --disable-autodetect --disable-shared --enable-static \
    --disable-network --disable-doc --disable-debug --disable-ffplay --disable-avdevice --disable-postproc \
    --enable-gpl --enable-libx264 --enable-protocol=file,pipe --enable-demuxer=bink,mov \
    --enable-muxer=mp4,rawvideo --enable-decoder=bink,binkaudio_dct,binkaudio_rdft,h264,aac \
    --enable-parser=h264,aac --enable-encoder=libx264,aac,rawvideo \
    --enable-filter=scale,pad,setsar,format,aresample,aformat,fps \
    --extra-cflags=-mmacosx-version-min=13.0 --extra-ldflags=-mmacosx-version-min=13.0
make -j"$jobs" ffmpeg ffprobe
cp ffmpeg ffprobe "$prefix/bin/"
