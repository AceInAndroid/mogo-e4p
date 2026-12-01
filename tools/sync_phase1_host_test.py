#!/usr/bin/env python3
"""Host regression tests for Phase 1 sync_apply_engine, mDNS packet builder and BLE wake HMAC."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mogo-sync-phase1-") as folder:
    binary = Path(folder) / "sync-phase1"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-deprecated-declarations",
        "-g", "-fsanitize=address,undefined",
        "-DSYNC_APPLY_HOST_TEST",
        "-Itools/book_storage_stubs",
        "-Itools/cloudzao_stubs",
        "-Imanaged_components/espressif__cjson/cJSON",
        "-Imain/services",
        "-Icomponents/wifi_transfer/include",
        "tools/sync_phase1_host_test.c",
        "main/services/sync_apply_engine.c",
        "main/services/ble_wake_protocol.c",
        "components/wifi_transfer/wifi_transfer_mdns.c",
        "managed_components/espressif__cjson/cJSON/cJSON.c",
        "-o", str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary)], check=True)
