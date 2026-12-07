#!/usr/bin/env bash
# Run clang-tidy over only the lines a pull request changed (CI: native-linux-build.yml).
#
#   scripts/run-clang-tidy-diff.sh <build dir> <base ref> <pathspec>...
#   scripts/run-clang-tidy-diff.sh build HEAD^1 'src/*.cpp' ':!src/3rdparty'
#
# <build dir> holds compile_commands.json. The tool is looked up by every name the distros use,
# because `apt-get install clang-tidy` does not put the same one on PATH everywhere: Ubuntu 24.04
# links an unversioned `clang-tidy-diff`, 26.04 (what `ubuntu-latest` rolled to) has only
# `clang-tidy-diff-<N>.py` and /usr/lib/llvm-<N>/share/clang/clang-tidy-diff.py. A missing tool is an
# error, never a pass: the check exists to stop findings landing.
set -euo pipefail

if [ "$#" -lt 3 ]; then
    echo "usage: $0 <build dir> <base ref> <pathspec>..." >&2
    exit 2
fi
BUILD_DIR="$1"
BASE_REF="$2"
shift 2

find_tidy_diff() {
    local name path
    for name in clang-tidy-diff clang-tidy-diff.py; do
        if path="$(command -v "$name")"; then
            echo "$path"
            return 0
        fi
    done
    # Versioned scripts on PATH, then the LLVM install trees; `sort -V` takes the newest.
    path="$({
        compgen -c clang-tidy-diff- || true
    } | grep -E '^clang-tidy-diff-[0-9]+\.py$' | sort -Vu | tail -n1)"
    if [ -n "$path" ]; then
        command -v "$path"
        return 0
    fi
    path="$(ls /usr/lib/llvm-*/share/clang/clang-tidy-diff.py 2>/dev/null | sort -V | tail -n1 || true)"
    if [ -n "$path" ]; then
        echo "$path"
        return 0
    fi
    return 1
}

if ! TIDY_DIFF="$(find_tidy_diff)"; then
    echo "error: no clang-tidy-diff found (looked for clang-tidy-diff, clang-tidy-diff.py," >&2
    echo "       clang-tidy-diff-<N>.py and /usr/lib/llvm-*/share/clang/clang-tidy-diff.py)." >&2
    echo "       Install clang-tidy, or clang-tools on distros that split the scripts out." >&2
    exit 127
fi
if [ ! -f "$BUILD_DIR/compile_commands.json" ]; then
    echo "error: $BUILD_DIR/compile_commands.json not found (configure and build first)" >&2
    exit 2
fi

echo "clang-tidy-diff: $TIDY_DIFF ($(clang-tidy --version | sed -n 's/.*version \([0-9.]*\).*/\1/p' | head -1))"
# A .py script without the executable bit still runs through the interpreter.
run=("$TIDY_DIFF")
[ -x "$TIDY_DIFF" ] || run=(python3 "$TIDY_DIFF")
git diff -U0 "$BASE_REF" -- "$@" | "${run[@]}" -p1 -path "$BUILD_DIR" -quiet
