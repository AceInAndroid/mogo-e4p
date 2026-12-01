#!/usr/bin/env python3
"""Exercise the real audio HAL with scripted UART, I2S, and a virtual clock."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mogo-audio-hal-") as folder:
    binary = Path(folder) / "audio-hal"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-fsanitize=address,undefined",
        "-Itools/audio_hal_stubs", "-Itools/tts_host_stubs", "-Itools/book_storage_stubs",
        "-Icomponents/audio_hal/include", "tools/audio_hal_host_test.c",
        "components/audio_hal/audio_output.c", "components/audio_hal/bt_audio_bh1098.c",
        "components/audio_hal/bt_audio_protocol.c", "-o", str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary)], check=True)
