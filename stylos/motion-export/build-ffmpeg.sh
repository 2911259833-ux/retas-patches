#!/usr/bin/env bash
# Run with MSYS2 bash and an x86_64 MinGW-w64 C compiler.
set -euo pipefail
export PATH="/usr/bin:$PATH"
command -v cmp >/dev/null
out=$(cygpath -au "$1")
work=$(cygpath -au "$2")
here=$(cd "$(dirname "$0")" && pwd)
cc=${RETAS_FFMPEG_CC:-x86_64-w64-mingw32-gcc}
case "$("$cc" -dumpmachine)" in x86_64-w64-mingw32*) ;; *) exit 2 ;; esac
version=7.1.3
archive=ffmpeg-$version.tar.xz
mkdir -p "$out" "$work"
cd "$work"
if ! test -f "$archive"; then
    curl -fL --retry 2 "https://ffmpeg.org/releases/$archive" -o "$archive.download"
    mv "$archive.download" "$archive"
fi
echo "f0bf043299db9e3caacb435a712fc541fbb07df613c4b893e8b77e67baf3adbe  $archive" | sha256sum -c -
# Always extract into a clean directory so the shipped source matches the DLLs.
build=$(mktemp -d "$work/encode.XXXXXX")
tar -xf "$archive" -C "$build"
cd "$build/ffmpeg-$version"
./configure --cc="$cc" --target-os=mingw32 --arch=x86_64 --enable-shared --disable-static \
    --disable-gpl --disable-nonfree --disable-version3 --disable-autodetect --disable-everything \
    --disable-pthreads --enable-w32threads --disable-programs --disable-doc --disable-network --enable-x86asm --disable-debug \
    --disable-avfilter --disable-avdevice --disable-swresample --disable-postproc \
    --enable-encoder=mpeg4 --enable-muxer=mp4,avi,matroska --enable-protocol=file
grep -Fq '#define FFMPEG_LICENSE "LGPL version 2.1 or later"' config.h
# MinGW can expose POSIX clocks through a separate winpthread runtime even
# with pthreads disabled. Select FFmpeg's native Windows time/sleep fallback.
sed -i -E 's/^(#define HAVE_(CLOCK_GETTIME|NANOSLEEP|USLEEP)) 1$/\1 0/' config.h
make -j"${RETAS_BUILD_JOBS:-4}"
"$cc" -O2 -shared -s -I. "$here/encoder.c" -o "$out/StylosVideoEncoder.dll" \
    -Llibavcodec -Llibavformat -Llibavutil -Llibswscale -lavformat -lavcodec -lswscale -lavutil
cp libavcodec/avcodec-61.dll libavformat/avformat-61.dll libavutil/avutil-59.dll libswscale/swscale-8.dll "$out/"
for dll in "$out"/{StylosVideoEncoder,avcodec-61,avformat-61,avutil-59,swscale-8}.dll; do
    imports=$(objdump -p "$dll" | awk '/DLL Name:/ {print tolower($3)}')
    for dependency in $imports; do
        case "$dependency" in
            avcodec-61.dll|avformat-61.dll|avutil-59.dll|swscale-8.dll|kernel32.dll|bcrypt.dll|msvcrt.dll|ucrtbase.dll|api-ms-win-*.dll) ;;
            *) echo "Unexpected DLL dependency: $dependency" >&2; exit 1 ;;
        esac
    done
done
cp COPYING.LGPLv2.1 "$out/FFmpeg-LGPL-2.1.txt"
cp COPYING.GPLv2 "$out/FFmpeg-GPL-2.txt"
cp "$work/$archive" "$out/"
cp "$here/build-ffmpeg.sh" "$here/encoder.c" "$out/"
