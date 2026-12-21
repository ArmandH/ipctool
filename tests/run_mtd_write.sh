#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/ipctool.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
sed -n '/^bool mtd_write(/,/^}/p' src/mtd.c > "$tmp/mtd_write_under_test.h"
test -s "$tmp/mtd_write_under_test.h"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -O2 -UNDEBUG -I"$tmp" \
    tests/test_mtd_write.c -o "$tmp/test"
"$tmp/test"
