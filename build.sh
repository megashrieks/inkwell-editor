#!/bin/sh
# Native Inkwell Editor build for Linux (X11/GL) and macOS (Cocoa/Metal) with clang++ 23+.
#   ./build.sh                      debug: builds build/debug/editor (ASan + UBSan, IW_DEBUG=1, IW_DEV=1)
#   ./build.sh debug                same as ./build.sh
#   ./build.sh release              builds ONLY lean stripped build/release/editor (IW_DEBUG=0, IW_DEV=0)
#   ./build.sh tests [filter...]    builds build/tests/debug/editor_tests and runs it
#   ./build.sh debug tests [...]    same as ./build.sh tests [...]
#   ./build.sh release tests [...]  builds build/tests/release/editor_tests and runs it
#
# Environment variables:
#   INKWELL_DIR      Path to Inkwell library checkout (default: deps/inkwell)
#   CXX / IW_LLVM    Override clang++ 23+ compiler lookup
#   IW_APP_VERSION   Override embedded application version string
set -eu

cd "$(dirname "$0")"
ROOT=$PWD

CONFIG=debug
case "${1:-}" in
  release) CONFIG=release ;;
  debug) CONFIG=debug ;;
esac

TESTS_ONLY=
case "${1:-}:${2:-}" in
  tests:*) TESTS_ONLY=1; shift ;;
  debug:tests|release:tests) TESTS_ONLY=1; shift 2 ;;
  debug:*|release:*) shift ;;
esac

INKWELL_DIR=${INKWELL_DIR:-deps/inkwell}
if [ ! -f "$INKWELL_DIR/src/inkwell.cpp" ]; then
  echo "error: Inkwell library not found at '$INKWELL_DIR' (missing src/inkwell.cpp)." >&2
  echo "Set INKWELL_DIR to a valid Inkwell checkout or place it at deps/inkwell." >&2
  exit 1
fi
INKWELL_ABS=$(cd "$INKWELL_DIR" && pwd)

# Compiler lookup: $CXX, else $IW_LLVM/clang++, else clang++-26..clang++-23, clang++ (require major >= 23).
CXX_SKIPPED=
cxx_candidate() {
  v=$("$1" --version 2>/dev/null | sed -n 's/.*clang version \([0-9][0-9.]*\).*/\1/p' | head -n 1)
  case "${v%%.*}" in
    ''|*[!0-9]*) CXX_SKIPPED="$CXX_SKIPPED, no clang version from $1" ;;
    *) if [ "${v%%.*}" -ge 23 ]; then CXX=$1; else CXX_SKIPPED="$CXX_SKIPPED, clang $v from $1"; fi ;;
  esac
}
if [ -n "${CXX:-}" ]; then
  c=$CXX
  CXX=
  cxx_candidate "$c"
else
  CXX=
  if [ -n "${IW_LLVM:-}" ]; then cxx_candidate "$IW_LLVM/clang++"; fi
  for c in clang++-26 clang++-25 clang++-24 clang++-23 clang++; do
    if [ -z "$CXX" ] && command -v "$c" >/dev/null 2>&1; then cxx_candidate "$c"; fi
  done
fi
if [ -z "$CXX" ]; then
  if [ -n "$CXX_SKIPPED" ]; then echo "error: clang++ 23 or newer not found (skipped ${CXX_SKIPPED#, })." >&2
  else echo "error: clang++ not found." >&2
  fi
  echo "Set CXX to clang++ 23+, or IW_LLVM to the bin directory of LLVM 23.1.7." >&2
  exit 1
fi

if [ -n "$TESTS_ONLY" ]; then
  OUT="build/tests/$CONFIG"
else
  OUT="build/$CONFIG"
fi
GEN="$OUT/gen"
OBJ="$OUT/obj"
mkdir -p "$GEN" "$OBJ"

OS=$(uname -s)

# macOS: compile Metal shaders to an embedded metallib header incrementally.
if [ "$OS" = Darwin ]; then
  SHADERS="$INKWELL_ABS/src/gpu/shaders"
  if [ ! -f "$GEN/quad_metallib.h" ] || [ -n "$(find "$SHADERS" -newer "$GEN/quad_metallib.h")" ]; then
    xcrun -sdk macosx metal -c "$SHADERS/quad.metal" -I "$SHADERS" -o "$GEN/quad.air"
    xcrun -sdk macosx metallib "$GEN/quad.air" -o "$GEN/quad.metallib"
    {
      echo "static const unsigned char kQuadMetallib[] = {"
      od -An -tx1 -v "$GEN/quad.metallib" | sed -e 's/[0-9a-f][0-9a-f]/0x&,/g'
      echo "};"
    } > "$GEN/quad_metallib.h"
  fi
fi

"$CXX" --version | head -n 1

BASE_FLAGS="-std=c++20 -Wall -Wextra -Werror -Wno-missing-field-initializers -fno-exceptions -fno-rtti"
LINK_FLAGS=""
CPU_OBJ=""

if [ "$CONFIG" = debug ]; then
  CFG_FLAGS="-g -O0 -DIW_DEBUG=1 -DIW_DEV=1 -fsanitize=address,undefined -fsanitize-address-use-after-return=always -fno-sanitize-recover=all"
  RT_FLAGS="-fsanitize=address,undefined"
else
  if [ -n "$TESTS_ONLY" ]; then
    DEV_DEF="-DIW_DEV=1"
  else
    DEV_DEF="-DIW_DEV=0"
  fi
  CFG_FLAGS="-O2 -DIW_DEBUG=0 $DEV_DEF"
  RT_FLAGS=""
  if [ "$OS" = Linux ]; then
    CFG_FLAGS="$CFG_FLAGS -ffunction-sections -fdata-sections"
    LINK_FLAGS="$LINK_FLAGS -Wl,--gc-sections"
    case "$("$CXX" -dumpmachine)" in
      x86_64-*)
        "$CXX" -std=c++20 -O2 -Wall -Wextra -Werror -march=x86-64 -c "$INKWELL_ABS/src/platform/x86_64_v2.cpp" -o "$OBJ/x86_64_v2.o"
        CFG_FLAGS="$CFG_FLAGS -march=x86-64-v2"
        CPU_OBJ="$OBJ/x86_64_v2.o"
        ;;
    esac
  elif [ "$OS" = Darwin ]; then
    LINK_FLAGS="$LINK_FLAGS -Wl,-dead_strip"
  fi
fi

LANG_FLAGS=""
if [ "$OS" = Darwin ]; then
  LANG_FLAGS="-x objective-c++ -fobjc-arc"
fi

do_compile() {
  src=$1
  dst=$2
  shift 2
  if [ "$CONFIG" = release ]; then
    "$CXX" $BASE_FLAGS $CFG_FLAGS $LANG_FLAGS \
      -ffile-prefix-map="$ROOT=." -ffile-prefix-map="$INKWELL_ABS=deps/inkwell" \
      -I src -I "$INKWELL_ABS/src" -I "$GEN" "$@" -c "$src" -o "$dst"
  else
    "$CXX" $BASE_FLAGS $CFG_FLAGS $LANG_FLAGS \
      -I src -I "$INKWELL_ABS/src" -I "$GEN" "$@" -c "$src" -o "$dst"
  fi
}

do_link() {
  out=$1
  shift
  if [ "$OS" = Darwin ]; then
    "$CXX" $RT_FLAGS $LINK_FLAGS "$@" -o "$out" \
      -lpthread -lm -framework Cocoa -framework CoreText -framework Metal -framework QuartzCore -framework UniformTypeIdentifiers
  else
    "$CXX" $RT_FLAGS $LINK_FLAGS "$@" -o "$out" -lX11 -ldl -lpthread -lm
  fi
}

if [ -n "$TESTS_ONLY" ]; then
  do_compile src/inkwell_debug.cpp "$OBJ/inkwell_test.o" -I "$INKWELL_ABS/tests" -DIW_EXCLUDE_FS -include test_hooks.h
  do_compile src/editor_fonts.cpp "$OBJ/editor_fonts.o" --embed-dir="$INKWELL_ABS/tools/docsite/assets/fonts"
  do_compile tests/editor_tests.cpp "$OBJ/editor_tests.o" -I "$INKWELL_ABS/tests"
  if [ -n "$CPU_OBJ" ]; then
    do_link "$OUT/editor_tests" "$OBJ/editor_tests.o" "$OBJ/editor_fonts.o" "$OBJ/inkwell_test.o" "$CPU_OBJ"
  else
    do_link "$OUT/editor_tests" "$OBJ/editor_tests.o" "$OBJ/editor_fonts.o" "$OBJ/inkwell_test.o"
  fi
  "$OUT/editor_tests" "$@"
  exit 0
fi

if [ "$CONFIG" = release ]; then
  INKWELL_TU=src/inkwell_ship.cpp
else
  INKWELL_TU=src/inkwell_debug.cpp
fi

do_compile "$INKWELL_TU" "$OBJ/inkwell.o"
do_compile src/editor_fonts.cpp "$OBJ/editor_fonts.o" --embed-dir="$INKWELL_ABS/tools/docsite/assets/fonts"
if [ -n "${IW_APP_VERSION:-}" ]; then
  do_compile src/editor.cpp "$OBJ/editor.o" "-DIW_APP_VERSION=\"$IW_APP_VERSION\""
else
  do_compile src/editor.cpp "$OBJ/editor.o"
fi

if [ -n "$CPU_OBJ" ]; then
  do_link "$OUT/editor" "$OBJ/editor.o" "$OBJ/editor_fonts.o" "$OBJ/inkwell.o" "$CPU_OBJ"
else
  do_link "$OUT/editor" "$OBJ/editor.o" "$OBJ/editor_fonts.o" "$OBJ/inkwell.o"
fi

if [ "$CONFIG" = release ]; then
  if [ "$OS" = Darwin ]; then
    strip -x "$OUT/editor"
  else
    if command -v llvm-strip >/dev/null 2>&1; then
      llvm-strip --strip-all "$OUT/editor"
    elif command -v strip >/dev/null 2>&1; then
      strip --strip-all "$OUT/editor"
    fi
  fi
fi

SIZE=$(wc -c < "$OUT/editor" | tr -d ' ')
echo "$OUT/editor: $SIZE bytes"
