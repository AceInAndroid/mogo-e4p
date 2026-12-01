#!/usr/bin/env python3
"""中文：用宿主线程运行听书流水线。/ English: Run narration workers on host threads."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mogo-tts-") as folder:
    binary = Path(folder) / "tts"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
        "-fsanitize=address,undefined", "-g", "-pthread", "-Itools/tts_host_stubs", "-Itools/book_storage_stubs",
        "-Imain/book", "-Imain/services", "-Icomponents/audio_hal/include",
        "tools/tts_pipeline_host_test.c", "main/services/tts_service.c", "main/services/tts_decoder.c",
        "main/book/tts_text_segmenter.c", "components/audio_hal/bt_audio_protocol.c", "-o", str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary), str(root / "tools/fixtures/tts/tone.mp3")], check=True)
