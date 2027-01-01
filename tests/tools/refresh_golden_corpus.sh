#!/bin/sh
# Refresh the versioned golden corpus using the built gate test binary.
# Usage: tests/tools/refresh_golden_corpus.sh [path-to-golden_corpus_gate_test]
set -eu

ROOT=$(git rev-parse --show-toplevel)
if [ "$#" -ge 1 ]; then
    BIN="$1"
elif [ -x "$ROOT/../build/LabSound/bin/golden_corpus_gate_test" ]; then
    BIN="$ROOT/../build/LabSound/bin/golden_corpus_gate_test"
elif [ -x "$ROOT/build/LabSound/bin/golden_corpus_gate_test" ]; then
    BIN="$ROOT/build/LabSound/bin/golden_corpus_gate_test"
else
    echo "golden_corpus_gate_test binary not found; pass its path as the first argument" >&2
    exit 1
fi

COMMIT=$(git -C "$ROOT" rev-parse HEAD)
echo "Refreshing golden corpus with pinned commit $COMMIT using $BIN"
LABSOUND_GOLDEN_REFRESH=1 LABSOUND_GOLDEN_COMMIT="$COMMIT" "$BIN"
echo "Review the changed files under tests/golden/v1, then run golden_corpus_gate_test."
