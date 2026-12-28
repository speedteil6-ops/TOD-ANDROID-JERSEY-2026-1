#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ANDROID_HOME="${ANDROID_HOME:-/usr/local/lib/android/sdk}"
NDK_VERSION="27.0.12077973"
NDK_ROOT="${ANDROID_NDK_ROOT:-$ANDROID_HOME/ndk/$NDK_VERSION}"
TOOLCHAIN="$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64"
API=26
BUILD_ROOT="${RUNNER_TEMP:-$ROOT/.build}/tod-ffmpeg"
SOURCE="$BUILD_ROOT/source"
PREFIX="$BUILD_ROOT/install"
OUT="$ROOT/app/src/main/cpp/third_party/ffmpeg"
JNI="$ROOT/app/src/main/jniLibs/arm64-v8a"

if [[ ! -x "$TOOLCHAIN/bin/aarch64-linux-android$API-clang" ]]; then
  echo "Android NDK toolchain not found: $TOOLCHAIN" >&2
  exit 1
fi

rm -rf "$BUILD_ROOT"
mkdir -p "$BUILD_ROOT" "$OUT/include" "$OUT/lib" "$JNI"
git clone --depth 1 --branch n7.1.1 https://github.com/FFmpeg/FFmpeg.git "$SOURCE"

cd "$SOURCE"
export PATH="$TOOLCHAIN/bin:$PATH"
export CC="$TOOLCHAIN/bin/aarch64-linux-android$API-clang"
export CXX="$TOOLCHAIN/bin/aarch64-linux-android$API-clang++"
export AR="$TOOLCHAIN/bin/llvm-ar"
export NM="$TOOLCHAIN/bin/llvm-nm"
export RANLIB="$TOOLCHAIN/bin/llvm-ranlib"
export STRIP="$TOOLCHAIN/bin/llvm-strip"

./configure \
  --prefix="$PREFIX" \
  --target-os=android \
  --arch=aarch64 \
  --cpu=armv8-a \
  --enable-cross-compile \
  --sysroot="$TOOLCHAIN/sysroot" \
  --cc="$CC" \
  --cxx="$CXX" \
  --ar="$AR" \
  --nm="$NM" \
  --ranlib="$RANLIB" \
  --strip="$STRIP" \
  --enable-pic \
  --enable-shared \
  --disable-static \
  --disable-programs \
  --disable-doc \
  --disable-debug \
  --disable-network \
  --disable-autodetect \
  --disable-everything \
  --disable-avdevice \
  --disable-avfilter \
  --disable-postproc \
  --disable-iconv \
  --disable-zlib \
  --enable-avformat \
  --enable-avcodec \
  --enable-avutil \
  --enable-swscale \
  --enable-swresample \
  --enable-demuxer=bink \
  --enable-decoder=bink,binkaudio_dct,binkaudio_rdft \
  --enable-protocol=file \
  --extra-cflags="-fPIC" \
  --extra-ldflags="-Wl,-z,max-page-size=16384"

make -j2
make install

cp -a "$PREFIX/include/." "$OUT/include/"
for component in avutil swresample avcodec avformat swscale; do
  library="$(find "$PREFIX/lib" -maxdepth 1 -type f -name "lib${component}.so.*" | sort | head -n 1)"
  if [[ -z "$library" ]]; then
    echo "Missing FFmpeg shared library: lib${component}.so" >&2
    exit 1
  fi
  soname="$("$TOOLCHAIN/bin/llvm-readelf" -d "$library" | sed -n 's/.*Library soname: \[\(.*\)\].*/\1/p' | head -n 1)"
  if [[ -z "$soname" ]]; then
    echo "Could not read SONAME from $library" >&2
    exit 1
  fi
  cp "$library" "$OUT/lib/$soname"
  cp "$library" "$OUT/lib/lib${component}.so"
  cp "$library" "$JNI/$soname"
  cp "$library" "$JNI/lib${component}.so"
done

mkdir -p "$ROOT/app/src/main/assets/licenses"
cp "$SOURCE/COPYING.LGPLv2.1" "$ROOT/app/src/main/assets/licenses/FFmpeg-LGPL-2.1.txt"

echo "FFmpeg Bink runtime installed for arm64-v8a."
"$TOOLCHAIN/bin/llvm-readelf" -d "$JNI/libavformat.so" | grep NEEDED || true
