#!/usr/bin/env bash
# Mutation testing with Mull (LLVM 14), run by `make mutation` in WSL.
#
# For each module given (default: the pure-logic modules), the script builds the
# module's own Unity test with the Mull compiler plugin, then runs mull-runner:
# Mull changes one operator or constant at a time in the module source (a
# "mutant": `>=` into `>`, `&&` into `||`, a constant + 1...) and runs the test
# binary against it. A mutant that makes a test fail is "killed"; one that
# survives shows code that no test checks. The score is killed / total.
#
# Mull checks one source file per compiler job, so every .c file is compiled on
# its own and the objects are linked afterwards.
#
# Usage: tools/mutation.sh [module ...]     e.g. tools/mutation.sh app/detector
# Env:   MULL_DIR  Mull install prefix (default ~/.local/opt/mull-14/usr)
#        CLANG     C compiler of the same LLVM (default clang-14)
set -euo pipefail

MULL_DIR="${MULL_DIR:-$HOME/.local/opt/mull-14/usr}"
CLANG="${CLANG:-clang-14}"
PLUGIN="$MULL_DIR/lib/mull-ir-frontend-14"
RUNNER="$MULL_DIR/bin/mull-runner-14"
OUT="build/mutation"
DEFAULT_MODULES="app/detector app/channel_select app/hmi services/diag services/filter services/calib services/crc16 services/config services/eventlog services/scheduler"

if [ ! -x "$RUNNER" ] || [ ! -f "$PLUGIN" ]; then
    echo "Mull not found in $MULL_DIR (see README, 'Mutation testing')." >&2
    exit 2
fi

modules="${*:-$DEFAULT_MODULES}"
lib_srcs=$(find common hal app services drivers -name '*.c' -not -name '*_avr.c' | sort)
mkdir -p "$OUT"
summary="$OUT/summary.txt"
: > "$summary"

for module in $modules; do
    name=$(basename "$module")
    src="$module/$name.c"
    test_src="tests/$module/test_$name.c"
    if [ ! -f "$src" ] || [ ! -f "$test_src" ]; then
        echo "skip $module: $src or $test_src missing" | tee -a "$summary"
        continue
    fi
    dir="$OUT/$name"
    rm -rf "$dir"
    mkdir -p "$dir/obj"
    # Only the module itself is mutated; the other sources are built the same way
    # so the binary links, but their mutants are filtered out by includePaths.
    cat > "$dir/mull.yml" <<EOF
mutators:
  - cxx_all
includePaths:
  - '.*/${src//\//\\/}'
timeout: 10000
EOF
    objs=()
    for f in $test_src $lib_srcs third_party/unity/unity.c; do
        obj="$dir/obj/$(echo "$f" | tr '/' '_').o"
        # The plugin reads the same config: only the module's mutants are compiled in.
        MULL_CONFIG="$dir/mull.yml" "$CLANG" -std=c99 -I. -Ithird_party/unity -O0 -g \
            -grecord-command-line -fpass-plugin="$PLUGIN" -c "$f" -o "$obj"
        objs+=("$obj")
    done
    "$CLANG" "${objs[@]}" -o "$dir/test_$name"
    echo "== mutation: $module"
    # The progress bars are dropped; the report keeps one line per mutant and the score.
    MULL_CONFIG="$dir/mull.yml" "$RUNNER" --reporters IDE --ide-reporter-show-killed \
        "$dir/test_$name" 2>&1 | grep -v -E '^[[:space:]]*\[[#-]+\]' > "$dir/report.txt" || true
    score=$(grep -Eo 'Mutation score: [0-9]+%' "$dir/report.txt" | tail -1 || true)
    survivors=$(grep -c 'Survived:' "$dir/report.txt" || true)
    echo "$module: ${score:-no score} survived=${survivors}" | tee -a "$summary"
done

echo "Summary in $summary; per-module reports in $OUT/<module>/report.txt"
