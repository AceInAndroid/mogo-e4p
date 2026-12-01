#!/usr/bin/env python3
"""用基线 CLT sanitizer 执行真实启动与主循环。
Run production boot selection/helper/loop with the baseline CLT sanitizer toolchain.
"""
import json
import sys
from pathlib import Path
import tempfile
from run_reader_baseline import ROOT, run, toolchain


def main():
    with tempfile.TemporaryDirectory(prefix="mogo-boot-resume-") as temporary:
        out = Path(temporary)
        env, compiler = toolchain(out)
        source = (ROOT / "main/app_main.c").read_text()
        begin = source.index("    app_lock_boot_gate(&hl, hw.touch, hw.sensor);")
        end = source.index('    rp_boot_mark("resume");', begin)
        selection = source[begin:end].replace("app_lock_boot_gate(&hl, hw.touch, hw.sensor)", "app_lock_boot_gate()")
        selection = selection.replace('    rp_boot_mark("lock");\n', "")
        (out / "boot_selection.inc").write_text(selection)
        (out / "app_font_context.h").write_text("#pragma once\n#include <stdbool.h>\nbool app_font_activate_system(void);\nbool app_font_activate_reading(void);\nbool app_font_retry_active(void);\n")
        inputs = [
            "tools/boot_resume_host_test.c", "tools/refresh_loop_test_boundary.c",
            "main/display/display_refresh.c", "main/display/display_refresh_policy.c",
            "main/platform/s31_input.c", "main/app/app_loop.c", "main/app/app_lifecycle.c",
            "main/services/storage_jobs.c", "main/app/app_input.c", "main/app/app_media.c",
            "main/app/app_navigation.c", "main/app/app_quick_layer.c",
            "tools/app_loop_stubs/touch_sampler_stub.c", "main/ui/ui_gesture.c",
            "main/ui/ui_quick_menu_input.c",
        ]
        includes = [out, "tools/app_loop_stubs", "main", "main/boot", "main/diagnostics",
                    "main/display", "main/lock", "main/ota", "main/power", "main/services",
                    "main/settings", "main/time", "components/ble_page_turner/include",
                    "components/board_support/include", "main/app", "main/ui", "main/book",
                    "tools/ui_gesture_stubs", "components/audio_hal/include"]
        power = out / "power.c"
        commands = [
            [sys.executable, "tools/power_dialog_host_test.py", "--input-c", str(power)],
            compiler + ["-std=c11", "-D_DEFAULT_SOURCE", "-DPOWER_KEY_SAMPLER_USB_TEST", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-g"]
            + ["-I" + str(path) for path in includes] + [str(power)] + inputs + ["-o", str(out / "test")],
            [str(out / "test")],
        ]
        results = []
        report = ROOT / "build/boot-resume/host.json"
        report.parent.mkdir(parents=True, exist_ok=True)
        for phase, command in zip(("power_fixture", "compile", "execute"), commands):
            result = run(command, env, 90)
            results.append({"phase": phase, **result})
            report.write_text(json.dumps(results, indent=2) + "\n")
            print(result["output"], end="", flush=True)
            if result["exit_code"]:
                return result["exit_code"]
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
