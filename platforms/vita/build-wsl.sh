#!/usr/bin/env bash
set -euo pipefail

VITASDK="${VITASDK:-/home/sophie/.cache/nier-vita/agent-standard-2026.08/vitasdk}"
export VITASDK
export PATH="$VITASDK/bin:$PATH"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="$ROOT/build-vita/wsl"
SYSROOT="$ROOT/build-vita/sysroot"
JOBS="${JOBS:-$(nproc)}"
TITLE_ID="${TITLE_ID:-MLVGXM001}"
APP_NAME="${APP_NAME:-Smash Melee VitaGXM}"

mkdir -p "$BUILD_DIR/game/obj" "$BUILD_DIR/game/sjis" "$BUILD_DIR/platform/obj" "$SYSROOT/arm-vita-eabi"

# 1. Populate local sysroot (does not mutate shared VITASDK)
if [[ ! -f "$SYSROOT/arm-vita-eabi/lib/libturbojpeg.a" ]]; then
    echo "==> Extracting vendored CI packages into local sysroot..."
    for pkg in "$ROOT"/tools/vita-ci-packages/*.pkg.tar.xz; do
        tar -xJf "$pkg" -C "$SYSROOT" arm-vita-eabi
    done
fi

if [[ ! -f "$SYSROOT/arm-vita-eabi/lib/libSceShaccCgExt.a" ]]; then
    echo "==> Building SceShaccCgExt into local sysroot..."
    DEPS="$ROOT/build-vita/deps"
    mkdir -p "$DEPS"
    if [[ ! -d "$DEPS/SceShaccCgExt/.git" ]]; then
        git init --quiet "$DEPS/SceShaccCgExt"
        git -C "$DEPS/SceShaccCgExt" fetch --quiet --depth 1 https://github.com/bythos14/SceShaccCgExt.git fb0e9d338525b067f3679ab33571323336493cca
        git -C "$DEPS/SceShaccCgExt" checkout --quiet --detach FETCH_HEAD
    fi
    cmake -S "$DEPS/SceShaccCgExt" -B "$DEPS/SceShaccCgExt/build" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_STANDARD=11 \
        -DCMAKE_INSTALL_PREFIX="$SYSROOT/arm-vita-eabi" \
        -DCMAKE_C_FLAGS="-I$SYSROOT/arm-vita-eabi/include"
    cmake --build "$DEPS/SceShaccCgExt/build" --target install --parallel "$JOBS"
fi

if [[ ! -f "$SYSROOT/arm-vita-eabi/lib/libvitashark.a" ]]; then
    echo "==> Building vitaShaRK into local sysroot..."
    DEPS="$ROOT/build-vita/deps"
    if [[ ! -d "$DEPS/vitaShaRK/.git" ]]; then
        git init --quiet "$DEPS/vitaShaRK"
        git -C "$DEPS/vitaShaRK" fetch --quiet --depth 1 https://github.com/Rinnegatamante/vitaShaRK.git df24065e65098b2d1ac533760109ad4367573f28
        git -C "$DEPS/vitaShaRK" checkout --quiet --detach FETCH_HEAD
    fi
    make -C "$DEPS/vitaShaRK" -j"$JOBS" \
        CFLAGS="-std=gnu11 -Wl,-q -O2 -ffast-math -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard -ftree-vectorize -I$SYSROOT/arm-vita-eabi/include"
    cp "$DEPS/vitaShaRK/libvitashark.a" "$SYSROOT/arm-vita-eabi/lib/"
    cp "$DEPS/vitaShaRK/source/vitashark.h" "$SYSROOT/arm-vita-eabi/include/"
fi

VERSION_RELEASE="$(python3 -c 'import json; print(json.load(open("'"$ROOT"'/platforms/vita/version.json"))["release"])')"
VERSION_APP="$(python3 -c 'import json; print(json.load(open("'"$ROOT"'/platforms/vita/version.json"))["app"])')"
BUILD_NUM="local"

CFG_FLAGS=(
    -O3 -ffunction-sections -fdata-sections
    -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard
    -fsigned-char
    -fno-math-errno -funsafe-math-optimizations -fno-signed-zeros
    -ffp-contract=fast
    -DNDEBUG -DMELEE_VITA_RELEASE=1
)

# 2. Build libmelee_vita_game.a (incremental, parallel)
GAME_ARCHIVE="$BUILD_DIR/game/libmelee_vita_game.a"
COMPAT_H="$ROOT/platforms/vita/vita_compat.h"
SJIS_PY="$ROOT/platforms/vita/sjis_literals.py"

export ROOT BUILD_DIR COMPAT_H SJIS_PY VERSION_RELEASE BUILD_NUM
GAME_LIST="$BUILD_DIR/game/sources.txt"
(
    find "$ROOT/src/melee" "$ROOT/src/sysdolphin" -name '*.c' ! -name 'debugconsole_main.c'
    echo "$ROOT/src/pc/vtxarray.c"
) | LC_ALL=C sort > "$GAME_LIST"

GAME_OBJS="$BUILD_DIR/game/objects.rsp"
: > "$GAME_OBJS"

compile_one_game() {
    local src="$1"
    local rel="${src#$ROOT/}"
    local objname="${rel//\//__}"
    objname="${objname%.c}.o"
    local obj="$BUILD_DIR/game/obj/$objname"

    if [[ -f "$obj" && "$obj" -nt "$src" && "$obj" -nt "$COMPAT_H" ]]; then
        return 0
    fi

    local compile_src="$src"
    local extra=()
    if python3 -c 'import re,sys; s=open(sys.argv[1],"rb").read().decode("utf-8","ignore"); sys.exit(0 if re.search(r"\"[^\"\n]*[^\x00-\x7F]", s) else 1)' "$src"; then
        local gen="$BUILD_DIR/game/sjis/${objname%.o}.c"
        python3 "$SJIS_PY" "$src" "$gen"
        compile_src="$gen"
        extra=(-iquote "$(dirname "$src")")
    fi

    arm-vita-eabi-gcc -std=c11 \
        -DTARGET_PC=1 -DTARGET_VITA=1 -DMELEE_PC=1 \
        -DMELEE_VITA_MODERN_DEBUG_MENU=1 \
        -DMELEE_VITA_RUNTIME_RESOLUTION_MENU=1 \
        -DMELEE_VITA_GPU_BUMP_DL=1 \
        -DMELEE_VITA_RELEASE_VERSION="\"$VERSION_RELEASE\"" \
        -DMELEE_VITA_BUILD_NUMBER="\"$BUILD_NUM\"" \
        -I"$ROOT/extern/aurora/include" -I"$ROOT/src" -I"$ROOT/src/sdk_include" -I"$ROOT/platforms/vita/game" \
        -Wno-all -Wno-extra \
        -Werror=int-conversion -Werror=implicit-function-declaration -Werror=incompatible-pointer-types \
        -fno-strict-aliasing -fno-short-enums -fwrapv -fgnu89-inline -Wno-scalar-storage-order \
        -O3 -ffunction-sections -fdata-sections \
        -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard \
        -fsigned-char -fno-math-errno -funsafe-math-optimizations -fno-signed-zeros -ffp-contract=fast \
        -DNDEBUG -DMELEE_VITA_RELEASE=1 \
        -include "$COMPAT_H" "${extra[@]}" -c "$compile_src" -o "$obj"
}
export -f compile_one_game

TOTAL_GAME="$(wc -l < "$GAME_LIST")"
echo "==> Building game sources ($TOTAL_GAME files, $JOBS jobs)..."
xargs -P "$JOBS" -I {} bash -c 'compile_one_game "$@"' _ {} < "$GAME_LIST"

while IFS= read -r src; do
    rel="${src#$ROOT/}"
    objname="${rel//\//__}"
    echo "\"$BUILD_DIR/game/obj/${objname%.c}.o\"" >> "$GAME_OBJS"
done < "$GAME_LIST"

if [[ ! -f "$GAME_ARCHIVE" ]] || find "$BUILD_DIR/game/obj" -name '*.o' -newer "$GAME_ARCHIVE" | grep -q .; then
    echo "==> Archiving libmelee_vita_game.a..."
    rm -f "$GAME_ARCHIVE"
    arm-vita-eabi-ar rcs "$GAME_ARCHIVE" "@$GAME_OBJS"
fi

# 3. Build platform sources
PLATFORM_SRCS=(
    extern/aurora/lib/dolphin/mtx/mtx.c
    extern/aurora/lib/dolphin/mtx/mtx44.c
    extern/aurora/lib/dolphin/mtx/mtxstack.c
    extern/aurora/lib/dolphin/mtx/mtxvec.c
    extern/aurora/lib/dolphin/mtx/quat.c
    extern/aurora/lib/dolphin/mtx/vec.c
    extern/aurora/lib/dolphin/thp/THPDec.cpp
    src/pc/misc.c
    platforms/vita/texture_decoder.c
    platforms/vita/vita_log.c
    platforms/vita/game/audio.c
    platforms/vita/game/card.c
    platforms/vita/game/compat.c
    platforms/vita/game/dvd.c
    platforms/vita/game/gx.c
    platforms/vita/game/gx_bump.c
    platforms/vita/game/gx_render.c
    platforms/vita/game/gx_submit.c
    platforms/vita/game/gxr_shader_cache.c
    platforms/vita/game/gxm_game.c
    platforms/vita/game/vgxm_bridge.c
    platforms/vita/game/heap.c
    platforms/vita/game/main.c
    platforms/vita/game/opening_audio.c
    platforms/vita/game/opening_movie.c
    platforms/vita/game/os.c
    platforms/vita/game/pad.c
    platforms/vita/game/pc_stubs.c
    platforms/vita/game/jpeg_hw.c
    platforms/vita/game/profiler_live.c
    platforms/vita/game/thp.c
    platforms/vita/game/vi.c
    platforms/vita/game/vita_options.c
    platforms/vita/game/vita_ui_draw.c
    platforms/vita/game/widescreen.c
)

COMMON_C=(
    -std=gnu11
    -DTARGET_PC=1 -DTARGET_VITA=1 -DMELEE_PC=1
    -DMELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION=2
    -DMELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION=0
    -DMELEE_VITA_INTERNAL_WIDTH=576 -DMELEE_VITA_INTERNAL_HEIGHT=328
    -DMELEE_VITA_GAMEPLAY_INTERNAL_WIDTH=960 -DMELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT=544
    -DMELEE_VITA_SCALED_SHADOW_FRAMES=1
    -DMELEE_VITA_SCALED_GX_COPY_FRAMES=1
    -DMELEE_VITA_RUNTIME_RESOLUTION_MENU=1
    -DMELEE_VITA_GPU_BUMP_DL=1
    -I"$ROOT/extern/aurora/include" -I"$ROOT/src" -I"$ROOT/src/sdk_include"
    -I"$ROOT/platforms/vita/game" -I"$SYSROOT/arm-vita-eabi/include"
    -Wall -Wextra -Werror -Wno-parentheses -fno-short-enums
    -include "$COMPAT_H" -c
    "${CFG_FLAGS[@]}"
)

COMMON_CPP=(
    -std=c++20
    -DTARGET_PC=1 -DTARGET_VITA=1 -DMELEE_PC=1
    -I"$ROOT/extern/aurora/include" -I"$ROOT/extern/aurora/lib"
    -I"$ROOT/src" -I"$ROOT/src/sdk_include" -I"$SYSROOT/arm-vita-eabi/include"
    -fno-exceptions -fno-rtti -fno-short-enums -c
    "${CFG_FLAGS[@]}"
)

echo "==> Building platform sources ($JOBS jobs)..."
PLAT_OBJS=()
PLAT_LIST="$BUILD_DIR/platform/sources.txt"
: > "$PLAT_LIST"
for rel in "${PLATFORM_SRCS[@]}"; do
    echo "$rel" >> "$PLAT_LIST"
    objname="${rel//\//__}"
    objname="${objname%.cpp}"
    objname="${objname%.c}"
    PLAT_OBJS+=("$BUILD_DIR/platform/obj/${objname}.o")
done

export SYSROOT
compile_one_platform() {
    local rel="$1"
    local src="$ROOT/$rel"
    local objname="${rel//\//__}"
    objname="${objname%.cpp}"
    objname="${objname%.c}"
    local obj="$BUILD_DIR/platform/obj/${objname}.o"

    if [[ "$rel" == *.cpp ]]; then
        arm-vita-eabi-g++ -std=c++20 \
            -DTARGET_PC=1 -DTARGET_VITA=1 -DMELEE_PC=1 \
            -I"$ROOT/extern/aurora/include" -I"$ROOT/extern/aurora/lib" \
            -I"$ROOT/src" -I"$ROOT/src/sdk_include" -I"$SYSROOT/arm-vita-eabi/include" \
            -fno-exceptions -fno-rtti -fno-short-enums -c \
            -O3 -ffunction-sections -fdata-sections \
            -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard \
            -fsigned-char -fno-math-errno -funsafe-math-optimizations -fno-signed-zeros \
            -ffp-contract=fast -DNDEBUG -DMELEE_VITA_RELEASE=1 \
            "$src" -o "$obj"
    else
        local extra=()
        if [[ "$rel" == "platforms/vita/vita_log.c" || "$rel" == "platforms/vita/game/vgxm_bridge.c" ]]; then
            extra=(-fshort-enums)
        fi
        arm-vita-eabi-gcc -std=gnu11 \
            -DTARGET_PC=1 -DTARGET_VITA=1 -DMELEE_PC=1 \
            -DMELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION=2 \
            -DMELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION=1 \
            -DMELEE_VITA_INTERNAL_WIDTH=576 -DMELEE_VITA_INTERNAL_HEIGHT=328 \
            -DMELEE_VITA_GAMEPLAY_INTERNAL_WIDTH=720 -DMELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT=408 \
            -DMELEE_VITA_SCALED_SHADOW_FRAMES=1 \
            -DMELEE_VITA_SCALED_GX_COPY_FRAMES=1 \
            -DMELEE_VITA_RUNTIME_RESOLUTION_MENU=1 \
            -DMELEE_VITA_GPU_BUMP_DL=1 \
            -I"$ROOT/extern/aurora/include" -I"$ROOT/src" -I"$ROOT/src/sdk_include" \
            -I"$ROOT/platforms/vita/game" -I"$SYSROOT/arm-vita-eabi/include" \
            -Wall -Wextra -Werror -Wno-parentheses -fno-short-enums \
            -include "$COMPAT_H" -c \
            -O3 -ffunction-sections -fdata-sections \
            -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard \
            -fsigned-char -fno-math-errno -funsafe-math-optimizations -fno-signed-zeros \
            -ffp-contract=fast -DNDEBUG -DMELEE_VITA_RELEASE=1 ${EXTRA_CFLAGS:-} \
            "${extra[@]}" "$src" -o "$obj"
    fi
}
export -f compile_one_platform
xargs -P "$JOBS" -I {} bash -c 'compile_one_platform "$@"' _ {} < "$PLAT_LIST"

ELF="$BUILD_DIR/melee-full.elf"
VELF="$BUILD_DIR/melee-full.velf"
EBOOT="$BUILD_DIR/eboot.bin"
SFO="$BUILD_DIR/param.sfo"
VPK="$BUILD_DIR/SmashMeleeVitaGXM.vpk"

echo "==> Linking ELF (pure-MIT VitaGXM, zero libvita2d, zero --wrap hacks)..."
arm-vita-eabi-gcc -fno-short-enums -Wl,-q -Wl,-z,nocopyreloc \
    -Wl,--defsym=__sce_headroom=0x1000 -Wl,--gc-sections -Wl,--no-enum-size-warning \
    -L"$SYSROOT/arm-vita-eabi/lib" \
    "${PLAT_OBJS[@]}" \
    -Wl,--start-group "$GAME_ARCHIVE" -Wl,--end-group \
    -lVitaGXM -lSceKernelDmacMgr_stub -lSceCtrl_stub -lScePower_stub -lSceDisplay_stub -lSceAudio_stub \
    -lSceJpeg_stub -lSceKernelThreadMgr_stub -lSceGxm_stub -lSceAppMgr_stub \
    -lSceTouch_stub -lSceCommonDialog_stub -lm -lSceProcessmgr_stub \
    -lSceSysmem_stub -lSceLibKernel_stub -lSceKernelModulemgr_stub -lSceSysmodule_stub \
    -lvitashark -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub_weak \
    -lturbojpeg -lstdc++ -pthread -o "$ELF"

arm-vita-eabi-strip --strip-debug "$ELF"
vita-elf-create "$ELF" "$VELF"
vita-make-fself -c "$VELF" "$EBOOT"
vita-mksfoex -s "TITLE_ID=$TITLE_ID" -s "APP_VER=$VERSION_APP" \
    -s "CONTENT_ID=EP9000-${TITLE_ID}_00-0000000000000000" \
    "$APP_NAME" "$SFO"

LIVEAREA="$ROOT/platforms/vita/livearea"
vita-pack-vpk -s "$SFO" -b "$EBOOT" \
    -a "$LIVEAREA/icon0.png=sce_sys/icon0.png" \
    -a "$LIVEAREA/pic0.png=sce_sys/pic0.png" \
    -a "$LIVEAREA/bg.png=sce_sys/livearea/contents/bg.png" \
    -a "$LIVEAREA/startup.png=sce_sys/livearea/contents/startup.png" \
    -a "$LIVEAREA/template.xml=sce_sys/livearea/contents/template.xml" \
    -a "$ROOT/platforms/vita/shadercache/warm5.bin=shadercache/warm5.bin" \
    -a "$ROOT/platforms/vita/assets/giga_bowser_costumes/PlGkRe.dat=costumes/PlGkRe.dat" \
    -a "$ROOT/platforms/vita/assets/giga_bowser_costumes/PlGkBu.dat=costumes/PlGkBu.dat" \
    -a "$ROOT/platforms/vita/assets/giga_bowser_costumes/PlGkBk.dat=costumes/PlGkBk.dat" \
    -a "$ROOT/platforms/vita/assets/giga_bowser_costumes/PlGkYe.dat=costumes/PlGkYe.dat" \
    -a "$ROOT/platforms/vita/assets/giga_bowser_costumes/PlGkWh.dat=costumes/PlGkWh.dat" \
    "$VPK"

echo "==> Built: $VPK ($(du -h "$VPK" | cut -f1))"
