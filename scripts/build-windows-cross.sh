#!/usr/bin/env bash
# Windows x64 build of ForeverViewer (viewer + race benchmark, Vulkan) from
# Linux with MinGW-w64, staged with every DLL it needs that Windows lacks.
#
#   scripts/build-windows-cross.sh [BUILD_DIR]
#
# BUILD_DIR defaults to build-windows. The package lands in BUILD_DIR/dist
# and BUILD_DIR/foreverviewer-windows-x64.zip: foreverviewer.exe,
# foreverviewer-race-benchmark.exe, the renderer as DLLs for hosts
# (libforeverviewer_render.dll, libforeverviewer_race.dll; import libraries
# in lib/, headers in include/), libvkd3d-shader-1.dll (the authored shader
# compiler), the Bink-only FFmpeg DLLs and licenses/. Vulkan comes from
# the system's loader (vulkan-1.dll, installed with every GPU driver).
# BUILD_DIR/foreverviewer-msvc-deps.zip holds what an MSVC build needs from
# here (see scripts/build-windows-msvc.ps1).
#
# Dependencies are built once into FVW_DEPS (default ~/fvw-deps): zlib,
# OpenSSL (libcrypto), libjpeg-turbo, GLFW and GLM static, FFmpeg as Bink-only
# LGPL DLLs. Environment: FVW_DEPS, JOBS, FVW_LAUNCHER (compiler launcher such
# as ccache), FVW_BUILD_WRAPPER (a command the project build runs under, such
# as a build lock), FVW_TARGETS (executables; default: the viewer and the
# race benchmark).
# Executables and DLLs link the MinGW runtime statically (-static).
# Needs: x86_64-w64-mingw32 gcc/g++ (posix threads), cmake, ninja, make,
# perl, patch, curl, pkg-config, zip.
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BUILD=$(realpath -m "${1:-build-windows}")
WORK=${FVW_DEPS:-$HOME/fvw-deps}
JOBS=${JOBS:-$(nproc)}
TARGETS=(${FVW_TARGETS:-foreverviewer foreverviewer-race-benchmark})
WRAPPER=(${FVW_BUILD_WRAPPER:-})
DOWNLOADS=$WORK/downloads
SOURCES=$WORK/sources-windows
PREFIX=$WORK/prefix-windows
TRIPLE=x86_64-w64-mingw32
LAUNCHER=()
if [[ -n ${FVW_LAUNCHER:-} ]]; then
    LAUNCHER=(-DCMAKE_C_COMPILER_LAUNCHER="$FVW_LAUNCHER"
              -DCMAKE_CXX_COMPILER_LAUNCHER="$FVW_LAUNCHER")
fi

say() { printf '\n== %s\n' "$*"; }
mkdir -p "$DOWNLOADS" "$SOURCES" "$PREFIX/.stamps"

fetch() {
    local file=$DOWNLOADS/$1
    if [[ ! -f $file ]] || ! echo "$3  $file" | sha256sum -c --quiet - 2>/dev/null; then
        curl -fL --retry 3 -o "$file.part" "$2"
        echo "$3  $file.part" | sha256sum -c --quiet -
        mv "$file.part" "$file"
    fi
}
unpack() {
    rm -rf "${SOURCES:?}/$2"
    case $1 in
        *.zip) python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' \
                   "$DOWNLOADS/$1" "$SOURCES" ;;
        *) tar -xf "$DOWNLOADS/$1" -C "$SOURCES" ;;
    esac
}
built() { [[ -f $PREFIX/.stamps/$1 ]]; }
stamp() { touch "$PREFIX/.stamps/$1"; }
license() { install -Dm644 "$2" "$PREFIX/licenses/$1.txt"; }

# Debian and Ubuntu default MinGW to the win32 thread model, which has no
# std::thread; put the posix compilers first under the plain names.
if command -v $TRIPLE-g++-posix >/dev/null; then
    mkdir -p "$WORK/bin"
    ln -sf "$(command -v $TRIPLE-gcc-posix)" "$WORK/bin/$TRIPLE-gcc"
    ln -sf "$(command -v $TRIPLE-g++-posix)" "$WORK/bin/$TRIPLE-g++"
    export PATH=$WORK/bin:$PATH
fi
TOOLCHAIN=$WORK/mingw-w64-x86_64.cmake
cat >"$TOOLCHAIN.part" <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $TRIPLE-gcc)
set(CMAKE_CXX_COMPILER $TRIPLE-g++)
set(CMAKE_RC_COMPILER $TRIPLE-windres)
set(CMAKE_AR $TRIPLE-ar)
set(CMAKE_RANLIB $TRIPLE-ranlib)
set(CMAKE_FIND_ROOT_PATH "$PREFIX" "/usr/$TRIPLE")
set(CMAKE_PREFIX_PATH "$PREFIX")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(ENV{PKG_CONFIG_LIBDIR} "$PREFIX/lib/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
EOF
# Rewritten only when it changes, so existing build trees stay valid.
if cmp -s "$TOOLCHAIN.part" "$TOOLCHAIN"; then rm "$TOOLCHAIN.part"; else mv "$TOOLCHAIN.part" "$TOOLCHAIN"; fi
cmake_dependency() {
    local source=$1; shift
    cmake -S "$SOURCES/$source" -B "$SOURCES/$source/build-windows" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
        -DBUILD_SHARED_LIBS=OFF "$@"
    cmake --build "$SOURCES/$source/build-windows" --parallel "$JOBS"
    cmake --install "$SOURCES/$source/build-windows"
}

if ! built zlib-1.3.1; then
    say "zlib"
    fetch zlib-1.3.1.tar.gz \
        https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz \
        9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
    unpack zlib-1.3.1.tar.gz zlib-1.3.1
    make -C "$SOURCES/zlib-1.3.1" -f win32/Makefile.gcc -j"$JOBS" \
        PREFIX=$TRIPLE- libz.a
    install -Dm644 "$SOURCES/zlib-1.3.1/libz.a" "$PREFIX/lib/libz.a"
    install -Dm644 -t "$PREFIX/include" \
        "$SOURCES/zlib-1.3.1/zlib.h" "$SOURCES/zlib-1.3.1/zconf.h"
    license zlib "$SOURCES/zlib-1.3.1/LICENSE"
    stamp zlib-1.3.1
fi
if ! built openssl-3.5.4; then
    say "OpenSSL (libcrypto)"
    fetch openssl-3.5.4.tar.gz \
        https://github.com/openssl/openssl/releases/download/openssl-3.5.4/openssl-3.5.4.tar.gz \
        967311f84955316969bdb1d8d4b983718ef42338639c621ec4c34fddef355e99
    unpack openssl-3.5.4.tar.gz openssl-3.5.4
    (cd "$SOURCES/openssl-3.5.4" &&
        ./Configure mingw64 no-shared no-tests no-apps no-docs no-module \
            --cross-compile-prefix=$TRIPLE- --prefix="$PREFIX" --libdir=lib &&
        make -j"$JOBS" build_libs &&
        make install_dev)
    license OpenSSL "$SOURCES/openssl-3.5.4/LICENSE.txt"
    stamp openssl-3.5.4
fi
if ! built libjpeg-turbo-3.1.2; then
    say "libjpeg-turbo"
    fetch libjpeg-turbo-3.1.2.tar.gz \
        https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.1.2/libjpeg-turbo-3.1.2.tar.gz \
        8f0012234b464ce50890c490f18194f913a7b1f4e6a03d6644179fa0f867d0cf
    unpack libjpeg-turbo-3.1.2.tar.gz libjpeg-turbo-3.1.2
    cmake_dependency libjpeg-turbo-3.1.2 -DENABLE_SHARED=OFF \
        -DENABLE_STATIC=ON -DWITH_SIMD=OFF -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF
    license libjpeg-turbo "$SOURCES/libjpeg-turbo-3.1.2/LICENSE.md"
    stamp libjpeg-turbo-3.1.2
fi
if ! built glfw-3.4; then
    say "GLFW"
    fetch glfw-3.4.zip \
        https://github.com/glfw/glfw/releases/download/3.4/glfw-3.4.zip \
        b5ec004b2712fd08e8861dc271428f048775200a2df719ccf575143ba749a3e9
    unpack glfw-3.4.zip glfw-3.4
    cmake_dependency glfw-3.4 -DGLFW_BUILD_EXAMPLES=OFF \
        -DGLFW_BUILD_TESTS=OFF -DGLFW_BUILD_DOCS=OFF
    license GLFW "$SOURCES/glfw-3.4/LICENSE.md"
    stamp glfw-3.4
fi
if ! built glm-1.0.1; then
    say "GLM"
    fetch glm-1.0.1.tar.gz \
        https://github.com/g-truc/glm/archive/refs/tags/1.0.1.tar.gz \
        9f3174561fd26904b23f0db5e560971cbf9b3cbda0b280f04d5c379d03bf234c
    unpack glm-1.0.1.tar.gz glm-1.0.1
    rm -rf "$PREFIX/include/glm"
    cp -r "$SOURCES/glm-1.0.1/glm" "$PREFIX/include/glm"
    license GLM "$SOURCES/glm-1.0.1/copying.txt"
    stamp glm-1.0.1
fi
if ! built ffmpeg-7.1.2-bink-dlls; then
    # FFmpeg only decodes the stadium screens' Bink videos. LGPL: it ships as
    # DLLs beside the executables.
    say "FFmpeg (Bink only, DLLs)"
    fetch ffmpeg-7.1.2.tar.xz https://ffmpeg.org/releases/ffmpeg-7.1.2.tar.xz \
        089bc60fb59d6aecc5d994ff530fd0dcb3ee39aa55867849a2bbc4e555f9c304
    unpack ffmpeg-7.1.2.tar.xz ffmpeg-7.1.2
    (cd "$SOURCES/ffmpeg-7.1.2" &&
        ./configure --prefix="$PREFIX" --target-os=mingw32 --arch=x86_64 \
            --cross-prefix=$TRIPLE- --enable-cross-compile \
            --disable-static --enable-shared \
            --extra-ldflags=-static-libgcc \
            --extra-libs='-Wl,-Bstatic -lwinpthread -Wl,-Bdynamic' \
            --disable-pthreads --enable-w32threads \
            --disable-programs --disable-doc --disable-everything \
            --disable-autodetect --disable-network --disable-x86asm \
            --disable-avdevice --disable-avfilter --disable-swresample \
            --enable-swscale --enable-demuxer=bink --enable-decoder=bink \
            --enable-protocol=file &&
        make -j"$JOBS" && make install)
    license FFmpeg "$SOURCES/ffmpeg-7.1.2/COPYING.LGPLv2.1"
    stamp ffmpeg-7.1.2-bink-dlls
fi

say "ForeverViewer"
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DCMAKE_BUILD_TYPE=Release -DOPENSSL_USE_STATIC_LIBS=ON \
    -DCMAKE_EXE_LINKER_FLAGS=-static -DCMAKE_SHARED_LINKER_FLAGS=-static \
    -DFOREVERVALIDATOR_BUILD_CLI=OFF -DFOREVERVALIDATOR_BUILD_TESTS=OFF \
    -DFOREVERVALIDATOR_BUILD_BENCHMARKS=ON -DFOREVERVALIDATOR_ENABLE_CUDA=OFF \
    -DFOREVERVIEWER_SHARED=ON "${LAUNCHER[@]}"
LIBRARIES=(foreverviewer_render foreverviewer_race)
"${WRAPPER[@]}" cmake --build "$BUILD" --parallel "$JOBS" --target "${TARGETS[@]}" \
    "${LIBRARIES[@]/%/_shared}"

say "Package"
DIST=$BUILD/dist
rm -rf "$DIST"
mkdir -p "$DIST/licenses"
for target in "${TARGETS[@]}"; do
    $TRIPLE-strip -o "$DIST/$target.exe" "$BUILD/$target.exe"
done
mkdir -p "$DIST/lib" "$DIST/include"
for library in "${LIBRARIES[@]}"; do
    $TRIPLE-strip --strip-unneeded -o "$DIST/lib$library.dll" "$BUILD/lib$library.dll"
    cp "$BUILD/lib$library.dll.a" "$DIST/lib/"
done
cp -r "$ROOT/include/foreverviewer" "$DIST/include/"
vkd3d=("$BUILD"/native-shader-compiler/*/build/.libs/libvkd3d-shader-1.dll)
if [[ ${#vkd3d[@]} -ne 1 || ! -f ${vkd3d[0]} ]]; then
    echo "expected one libvkd3d-shader-1.dll in $BUILD, found ${#vkd3d[@]}" >&2
    exit 1
fi
for dll in "${vkd3d[0]}" "$PREFIX"/bin/av*.dll "$PREFIX"/bin/sw*.dll; do
    $TRIPLE-strip -o "$DIST/$(basename "$dll")" "$dll"
done
cp "$PREFIX"/licenses/{zlib,OpenSSL,libjpeg-turbo,GLFW,GLM,FFmpeg}.txt "$DIST/licenses/"
install -m644 "$ROOT/LICENSE" "$DIST/licenses/ForeverViewer.txt"
install -m644 "$ROOT/LICENSES/DXVK.txt" "$DIST/licenses/DXVK.txt"
install -m644 "$BUILD"/native-shader-compiler/*/source/COPYING "$DIST/licenses/vkd3d.txt"
install -m644 "$BUILD/_deps/fv_glslang-src/LICENSE.txt" "$DIST/licenses/glslang.txt"
install -m644 "$BUILD/_deps/fv_vma-src/LICENSE.txt" "$DIST/licenses/VulkanMemoryAllocator.txt"
install -m644 "$BUILD/_deps/fv_spirv_cross-src/LICENSE" "$DIST/licenses/SPIRV-Cross.txt"
install -m644 "$BUILD/_deps/fv_spirv_headers-src/LICENSE" "$DIST/licenses/SPIRV-Headers.txt"
install -m644 "$BUILD/_deps/fv_mojoshader-src/LICENSE.txt" "$DIST/licenses/MojoShader.txt"
install -m644 "$BUILD/_deps/fv_mojoshader_assembler-src/LICENSE.txt" \
    "$DIST/licenses/MojoShader-assembler.txt"

# Every DLL an executable or a staged DLL imports must be staged or part of
# Windows (vulkan-1.dll comes with the GPU driver).
shopt -s nocasematch
system='^(kernel32|user32|gdi32|shell32|ole32|oleaut32|advapi32|comdlg32|winspool|uuid|ws2_32|crypt32|bcrypt|msvcrt|ucrtbase|api-ms-win-.*|vulkan-1|dwmapi|imm32|winmm|shlwapi|version|secur32|ntdll|setupapi|cfgmgr32)\.dll$'
for binary in "$DIST"/*.exe "$DIST"/*.dll; do
    for needed in $($TRIPLE-objdump -p "$binary" | sed -n 's/.*DLL Name: *//p'); do
        if [[ ! $needed =~ $system && ! -f $DIST/$needed ]]; then
            echo "$(basename "$binary") needs $needed, which is not staged" >&2
            exit 1
        fi
    done
done
shopt -u nocasematch
# What an MSVC build (scripts/build-windows-msvc.ps1) takes from here: the
# FFmpeg DLLs with their headers and MSVC import libraries, GLM, and the
# authored shader compiler (vkd3d's Autotools build needs a GNU toolchain).
SDK=$BUILD/msvc-deps
rm -rf "$SDK"
mkdir -p "$SDK/include" "$SDK/lib/pkgconfig" "$SDK/bin" "$SDK/vkd3d/build/.libs" "$SDK/vkd3d/source"
cp -r "$PREFIX"/include/{libavcodec,libavformat,libavutil,libswscale,glm} "$SDK/include/"
cp "$PREFIX"/bin/{avcodec,avformat,avutil,swscale}.lib "$SDK/lib/"
cp "$DIST"/av*.dll "$DIST"/sw*.dll "$SDK/bin/"
for pc in libavcodec libavformat libavutil libswscale; do
    sed -e 's|^prefix=.*|prefix=${pcfiledir}/../..|' -e 's|^libdir=.*|libdir=${prefix}/lib|' \
        -e 's|^includedir=.*|includedir=${prefix}/include|' \
        "$PREFIX/lib/pkgconfig/$pc.pc" >"$SDK/lib/pkgconfig/$pc.pc"
done
cp -r "$(dirname "$(dirname "$(dirname "${vkd3d[0]}")")")/source/include" "$SDK/vkd3d/source/"
cp "$DIST/libvkd3d-shader-1.dll" "${vkd3d[0]%/*}/libvkd3d-shader.dll.a" "$SDK/vkd3d/build/.libs/"
cp -r "$DIST/licenses" "$SDK/"
rm -f "$BUILD/foreverviewer-msvc-deps.zip"
(cd "$SDK" && zip -qr "$BUILD/foreverviewer-msvc-deps.zip" .)
rm -f "$BUILD/foreverviewer-windows-x64.zip"
(cd "$DIST" && zip -qr "$BUILD/foreverviewer-windows-x64.zip" .)
ls -la "$DIST" "$BUILD"/foreverviewer-*.zip
