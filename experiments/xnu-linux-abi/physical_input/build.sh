#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="$HERE/out"
mkdir -p "$OUT"
/usr/bin/xcrun clang -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -Wno-unused-function \
    -O2 -pthread "$HERE/input_queue.c" "$HERE/test_input_queue.c" \
    -o "$OUT/test-input-queue"
"$OUT/test-input-queue"
/usr/bin/xcrun clang -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -Wno-unused-function \
    -O2 -pthread "$HERE/input_queue.c" "$HERE/hid_server.c" \
    "$HERE/link_audit.c" -framework CoreFoundation -framework IOKit \
    -o "$OUT/hid-link-audit"
/usr/bin/otool -L "$OUT/hid-link-audit"
/usr/bin/nm -u "$OUT/hid-link-audit" | /usr/bin/grep 'IOHIDEvent' || true
