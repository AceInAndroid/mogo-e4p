#!/usr/bin/env bash
# Compile with the sanitizer-tested compiler selected by dev.py.
set -euo pipefail
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
# Exercise the production draw selector with the host glyph backend.
PYTHONPATH=tools python3 - "$out/font_draw.inc" <<'PYTHON'
from pathlib import Path
import sys
from home_cover_cache_host_test import function
source = Path('main/font/ttf_font.c')
Path(sys.argv[1]).write_text('\n'.join(function(name, source) for name in
                                      ('ttf_draw_set_runs', 'run_slot_at', 'run_apply')))
PYTHON
cc -I"$out" -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Imain/book -Imain -Imain/diagnostics -Imain/display -Imain/settings \
    -Itools/book_layout_stubs -Itools/book_source_host_stubs tools/font_run_host_test.c \
    main/book/reader_session.c main/book/book_hyphen_en.c main/book/html_text.c -o "$out/test"
"$out/test"
