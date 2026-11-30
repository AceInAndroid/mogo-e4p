#!/usr/bin/env python3
"""中文：编译真实重排模块并注入失败。/ English: Compile real reflow control and inject failures."""
from pathlib import Path
import subprocess
import tempfile
from home_cover_cache_host_test import function

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="reader-reflow-") as directory:
    binary = Path(directory) / "reflow"
    subprocess.run([
        "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g",
        "-fsanitize=address,undefined", "-Itools/book_layout_stubs", "-Itools/book_source_host_stubs",
        "-Imain/book", "-Imain", "-Imain/settings", "tools/reader_reflow_host_test.c", "main/book/reader_reflow.c",
        "-o", str(binary),
    ], cwd=ROOT, check=True)
    subprocess.run([str(binary)], cwd=ROOT, check=True)

    # 字体选择保留独立适配，直接提取真实分支注入故障。/ Extract the real font-selection adapter for independent failure injection.
    source = ROOT / "main/apps/app_book.c"
    (Path(directory) / "reader_font_reflow.inc").write_text(
        function("reader_reflow_redraw", source) + "\n" + function("select_reading_font_item", source) + "\n",
        encoding="utf-8",
    )
    font_binary = Path(directory) / "font-reflow"
    subprocess.run([
        "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-fsanitize=address,undefined",
        "-I", directory, "-Imain/book", "tools/reader_font_reflow_host_test.c", "-o", str(font_binary),
    ], cwd=ROOT, check=True)
    subprocess.run([str(font_binary)], cwd=ROOT, check=True)
