#!/bin/sh
# Verifies that the shipping Release binary (build/release/editor) is strictly lean:
# - exists and is non-empty, with no test binary in build/release/
# - raw binary bytes contain zero debug/dev/bench/capture/test strings
# - rejects --screenshot, --bench, --plugins, --theme, --palette with exit code 2 and clean user diagnostics
# - accepts --version and --help with exit code 0 and clean user output
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
EXE=${1:-"$ROOT/build/release/editor"}

if [ ! -f "$EXE" ]; then
  echo "error: Release binary not found: $EXE" >&2
  exit 1
fi
SIZE=$(wc -c < "$EXE" | tr -d ' ')
if [ "$SIZE" -le 0 ]; then
  echo "error: Release binary is empty: $EXE" >&2
  exit 1
fi

RELEASE_DIR=$(dirname "$EXE")
if [ -e "$RELEASE_DIR/editor_tests" ] || [ -e "$RELEASE_DIR/tests" ]; then
  echo "error: unexpected test binary in $RELEASE_DIR" >&2
  exit 1
fi

for needle in \
  '--screenshot' \
  '--bench' \
  '--scenario' \
  '--blocks' \
  '--plugins' \
  '--theme' \
  '--palette' \
  'IW_EDITOR_CAPTURE_ONLY_V1' \
  'capture-only' \
  'build\debug\' \
  'get_by_test_id' \
  'query_all_by_role' \
  'test_editor_app'
do
  if LC_ALL=C grep -a -F -q -- "$needle" "$EXE"; then
    echo "error: forbidden string found in Release binary: $needle" >&2
    exit 1
  fi
done

WORK="$ROOT/build/hygiene-$$"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT HUP INT TERM

# --screenshot must exit 2, create no file, and never mention debug or build\debug
SHOT="$WORK/out.png"
RC=0
"$EXE" --screenshot / "$SHOT" >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 2 ]; then
  echo "error: --screenshot exited $RC, expected 2" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi
if [ -e "$SHOT" ]; then
  echo "error: --screenshot unexpectedly created $SHOT" >&2
  exit 1
fi
if grep -i -q 'debug' "$WORK/err.txt"; then
  echo "error: --screenshot stderr leaked debug wording:" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi
if ! grep -F -q -- 'unknown option: --screenshot' "$WORK/err.txt"; then
  echo "error: --screenshot stderr missing clean unknown option message:" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi

# --bench and --plugins must exit 2
RC=0
"$EXE" --bench >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 2 ]; then
  echo "error: --bench exited $RC, expected 2" >&2
  exit 1
fi

RC=0
"$EXE" --plugins none >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 2 ]; then
  echo "error: --plugins none exited $RC, expected 2" >&2
  exit 1
fi

RC=0
"$EXE" --theme dark >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 2 ]; then
  echo "error: --theme dark exited $RC, expected 2" >&2
  exit 1
fi
if ! grep -F -q -- 'unknown option: --theme' "$WORK/err.txt"; then
  echo "error: --theme stderr missing clean unknown option message:" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi

RC=0
"$EXE" --palette fathom-gold >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 2 ]; then
  echo "error: --palette fathom-gold exited $RC, expected 2" >&2
  exit 1
fi
if ! grep -F -q -- 'unknown option: --palette' "$WORK/err.txt"; then
  echo "error: --palette stderr missing clean unknown option message:" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi

# --version must exit 0 and print version
RC=0
"$EXE" --version >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 0 ]; then
  echo "error: --version exited $RC, expected 0" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi
if ! grep -E -q 'inkwell-editor[[:space:]]+[^[:space:]]+' "$WORK/out.txt"; then
  echo "error: --version output missing version string:" >&2
  cat "$WORK/out.txt" >&2
  exit 1
fi

# --help must exit 0 and never mention --screenshot, --bench, --plugins, --theme, or --palette
RC=0
"$EXE" --help >"$WORK/out.txt" 2>"$WORK/err.txt" || RC=$?
if [ "$RC" -ne 0 ]; then
  echo "error: --help exited $RC, expected 0" >&2
  cat "$WORK/err.txt" >&2
  exit 1
fi
for bad in '--screenshot' '--bench' '--plugins' '--theme' '--palette' 'capture-only'; do
  if grep -F -q -- "$bad" "$WORK/out.txt"; then
    echo "error: --help output leaked forbidden flag $bad" >&2
    exit 1
  fi
done

echo "Release hygiene passed: $EXE ($SIZE bytes), 0 forbidden strings, clean CLI behavior."
