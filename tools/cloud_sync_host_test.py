#!/usr/bin/env python3
"""Host regression tests for cloud_sync_service helpers."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mogo-cloud-sync-") as folder:
    binary = Path(folder) / "cloud-sync-test"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-deprecated-declarations",
        "-g", "-fsanitize=address,undefined",
        "-DCLOUD_SYNC_HOST_TEST",
        "-DSYNC_APPLY_HOST_TEST",
        "-Itools/book_storage_stubs",
        "-Itools/cloudzao_stubs",
        "-Imanaged_components/espressif__cjson/cJSON",
        "-Imain/services",
        "tools/cloud_sync_host_test.c",
        "main/services/cloud_sync_service.c",
        "main/services/sync_apply_engine.c",
        "managed_components/espressif__cjson/cJSON/cJSON.c",
        "-o", str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary)], check=True)
