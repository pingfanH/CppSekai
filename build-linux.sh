#!/usr/bin/env bash
# Also accept explicit invocations such as sh ./build-linux.sh.
if [ -z "${BASH_VERSION:-}" ]; then
    exec bash "$0" "$@"
fi

# Build the native Linux target.
#
# The Linux build keeps local chart playback and the SDL/OpenGL UI. Win32-only
# integrations such as chartdl process control, SMTC, native menus, shared-page
# multiplayer and 2D MV decoding are disabled by their platform stubs.
#
# Dependencies
#   * C++20 compiler
#   * SDL2 development files, found through pkg-config or SDL2_ROOT
#     (with Wayland or X11 support for an interactive desktop window)
#   * OpenGL development files, found through pkg-config or -lGL
#   * Fontconfig and FreeType development files, found through pkg-config
#
# Example when SDL2 is installed in a custom prefix
#   SDL2_ROOT=/opt/SDL2 bash build-linux.sh
set -e
cd "$(dirname "$0")"

# On NixOS the libraries can be installed without their development outputs
# being visible to pkg-config. Retry once with the project development shell.
has_pkg() { command -v pkg-config >/dev/null 2>&1 && pkg-config --exists "$@"; }
has_custom_sdl() { [ -n "${SDL2_ROOT:-}" ] && [ -f "$SDL2_ROOT/include/SDL2/SDL.h" ]; }
if [ -e /etc/NIXOS ] && [ "${CPSEKAI_NIX_BUILD:-}" != 1 ] && command -v nix-shell >/dev/null 2>&1; then
    if ! has_pkg gl fontconfig freetype2 || { ! has_pkg sdl2 && ! has_custom_sdl; }; then
        echo "build-linux.sh: loading build dependencies with nix-shell"
        CPSEKAI_NIX_BUILD=1 exec nix-shell ./shell.nix --run 'bash ./build-linux.sh'
    fi
fi

CXX="${CXX:-g++}"
OUT="${OUT:-build-linux/cppsekai}"

SDL_CFLAGS=()
SDL_LIBS=()
if has_pkg sdl2; then
    read -r -a SDL_CFLAGS <<< "$(pkg-config --cflags sdl2)"
    read -r -a SDL_LIBS <<< "$(pkg-config --libs sdl2)"
elif has_custom_sdl; then
    SDL_CFLAGS=(-I"$SDL2_ROOT/include/SDL2")
    if [ -d "$SDL2_ROOT/include-config-release/SDL2" ]; then
        SDL_CFLAGS+=(-I"$SDL2_ROOT/include-config-release/SDL2" -I"$SDL2_ROOT/include-config-release")
    fi
    SDL_LIB_DIR="$SDL2_ROOT/lib"
    if [ ! -d "$SDL_LIB_DIR" ] && [ -f "$SDL2_ROOT/libSDL2.a" ]; then
        SDL_LIB_DIR="$SDL2_ROOT"
    fi
    SDL_LIBS=(-L"$SDL_LIB_DIR" -lSDL2)
else
    echo "build-linux.sh: SDL2 development files were not found" >&2
    echo "Install SDL2 with pkg-config, or set SDL2_ROOT to its prefix." >&2
    exit 1
fi

GL_CFLAGS=()
GL_LIBS=(-lGL)
if has_pkg gl; then
    read -r -a GL_CFLAGS <<< "$(pkg-config --cflags gl)"
    read -r -a GL_LIBS <<< "$(pkg-config --libs gl)"
fi

if ! has_pkg fontconfig freetype2; then
    echo "build-linux.sh: install pkg-config and the Fontconfig and FreeType development packages." >&2
    exit 1
fi
read -r -a FONT_CFLAGS <<< "$(pkg-config --cflags fontconfig freetype2)"
read -r -a FONT_LIBS <<< "$(pkg-config --libs fontconfig freetype2)"

OUT_DIR="$(dirname "$OUT")"
mkdir -p "$OUT_DIR"

SOURCES=(
    main.cpp
    platform/*.cpp
    game/*.cpp
    core/native/src/mmw_preview.cpp
    core/native/mmw_port/*.cpp
    core/native/mmw_port/Rendering/*.cpp
    third_party/imgui/*.cpp
    third_party/imgui/misc/freetype/imgui_freetype.cpp
)

"$CXX" -std=c++20 -O2 \
    -DCPSEKAI_LINUX_BUILD -D_XM_NO_INTRINSICS_ -DImTextureID='void*' \
    -DIMGUI_ENABLE_FREETYPE \
    -I. -Ithird_party -Icore/native -Icore/native/src -Icore/native/generated \
    -Ithird_party/DirectXMath/Inc -Ithird_party/imgui \
    "${SDL_CFLAGS[@]}" "${GL_CFLAGS[@]}" "${FONT_CFLAGS[@]}" \
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
    "${SOURCES[@]}" \
    "${SDL_LIBS[@]}" "${GL_LIBS[@]}" "${FONT_LIBS[@]}" -ldl -pthread -lm \
    -o "$OUT"

# Keep the checkout's assets available next to the executable from any cwd.
if [ ! -e "$OUT_DIR/assets" ] && [ ! -L "$OUT_DIR/assets" ]; then
    ln -s "$PWD/assets" "$OUT_DIR/assets"
fi

echo "build OK -> $OUT"
