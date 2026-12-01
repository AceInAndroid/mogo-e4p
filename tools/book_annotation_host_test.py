#!/usr/bin/env python3
"""中文：编译生产 MGN1 存储并操作隔离目录。/ English: Build the production MGN1 store and exercise isolated storage."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys
import tempfile

from home_cover_cache_host_test import function

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mogo-annotations-") as folder:
    binary = Path(folder) / "annotations"
    page = ROOT / "main/apps/app_book.c"
    toc = ROOT / "main/apps/book_toc.c"
    toc_geometry = re.search(r"^enum \{ TOC_LEFT = [^}]+\};", toc.read_text(), re.M).group()
    routes = [toc_geometry] + [function(name, toc) for name in ("book_toc_row_rect", "toc_tab_rect", "book_toc_tab_at")]
    routes += [function(name, page) for name in (
        "center_note_at", "annotation_find", "dictionary_union", "dictionary_handle", "annotation_draft",
        "reader_notice_tick", "annotation_time", "annotation_saved", "note_editor_paint", "note_editor_tick",
        "note_editor_gesture",
        "annotation_action", "dictionary_gesture",
        "export_chapter_title", "book_center_action",
    )]
    (Path(folder) / "note_route_production.inc").write_text("\n".join(routes))
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=gnu11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror", "-Wno-deprecated-declarations",
        "-fsanitize=address,undefined", "-g", "-Itools/cloudzao_stubs", "-Itools/book_storage_stubs",
        "-Itools/tts_host_stubs", "-Itools/ui_gesture_stubs", "-Itools/html_text_stubs", f"-I{folder}",
        "-Imain/book", "-Imain/font", "-Icomponents/book_search/include", "-Imain/services", "-Imain/apps", "-Imain/ui", '-DANNOTATION_SD_ROOT="sd"', '-DANNOTATION_FLASH_ROOT="flash"',
        "tools/book_annotation_host_test.c", "main/book/book_annotation_store.c", "main/services/annotation_export_job.c",
        "main/ui/ui_note_editor.c", "main/ui/ui_ime.c", "main/ui/ui_text_edit.c", "main/ui/ui_reader_chrome.c",
        "main/book/reader_selection.c", "components/book_search/book_search.c", "-lz", "-o", str(binary),
    ] + ([] if sys.platform == "darwin" else ["-lcrypto"]), cwd=ROOT, check=True)
    subprocess.run([str(binary)], cwd=folder, check=True)
