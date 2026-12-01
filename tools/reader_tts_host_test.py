#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Exercise production reader narration orchestration with a deterministic page and service."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import tempfile
from home_cover_cache_host_test import function

root = Path(__file__).resolve().parents[1]
book = root / 'main/apps/app_book.c'
functions = ('reader_tts_mark', 'reader_tts_stop', 'reader_tts_next_on_page', 'reader_tts_previous_offset', 'reader_tts_enqueue',
             'reader_tts_stage_next', 'reader_tts_start', 'reader_tts_tick',
             'reader_tts_action', 'reader_tts_pair_pages', 'reader_tts_pair_pager', 'reader_tts_pair_action')
with tempfile.TemporaryDirectory(prefix='mogo-reader-tts-') as folder:
    unit = Path(folder) / 'reader_tts.c'
    fixture = (root / 'tools/reader_tts_host_test.c').read_text()
    pair_rows = re.search(r'^enum \{ READER_TTS_PAIR_ROWS .*', book.read_text(), flags=re.M).group()
    production = [pair_rows] + [function(name, book) for name in functions]
    unit.write_text(fixture.replace('/* PRODUCTION NARRATION */', '\n'.join(production)))
    binary = Path(folder) / 'reader_tts'
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
        '-std=c11', '-Wall', '-Wextra', '-Werror', '-g', '-fsanitize=address,undefined',
        '-Itools/book_storage_stubs', '-Icomponents/audio_hal/include', '-Imain/book', '-Imain/services',
        str(unit), 'main/book/tts_text_segmenter.c', '-o', str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary)], check=True)
