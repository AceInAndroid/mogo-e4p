#!/usr/bin/env bash
# Compile with the sanitizer-tested compiler selected by dev.py.
set -euo pipefail
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Imain/book -Imain -Imain/diagnostics -Imain/display -Imain/settings \
    -Itools/book_layout_stubs -Itools/book_source_host_stubs tools/font_run_host_test.c \
    main/book/reader_session.c main/book/book_hyphen_en.c main/book/html_text.c -o "$out/test"
"$out/test"
