#!/usr/bin/env python3
"""中文：使用基线 CLT/ASan/UBSan 探针执行进度存储故障与峰值回归。
English: Run progress storage fault and peak regressions with the baseline CLT/ASan/UBSan probe.
"""
import argparse
import json
from pathlib import Path
import tempfile

from run_reader_baseline import ROOT, run, toolchain


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline-source", type=Path,
                        help="Measure the original full-bucket verifier from this saved C source")
    parser.add_argument("--output", type=Path, default=ROOT / "build/progress-store-tests")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    binary = (args.output / "progress_store").resolve()
    flags = ["-std=c11", "-D_DEFAULT_SOURCE", "-Wall", "-Wextra", "-Werror", "-g",
             "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-pthread",
             "-Imain/book", "-Itools/book_storage_stubs", '-DPROGRESS_PARENT="."']
    if args.baseline_source:
        flags += ['-DPROGRESS_TEST_SOURCE="' + str(args.baseline_source.resolve()) + '"',
                  "-DPROGRESS_TEST_COPIES=2"]
    report = {}
    with tempfile.TemporaryDirectory(prefix="progress-store-cc-") as temporary:
        env, compiler = toolchain(Path(temporary))
        report.update(compiler=compiler, sanitizer_probe="passed")
        commands = [compiler + flags + ["tools/book_progress_store_host_test.c", "-o", str(binary)],
                    [str(binary)]]
        for step, command in zip(("compile", "run"), commands):
            print("progress storage " + step + ": START", flush=True)
            result = run(command, env, 180)
            (args.output / (step + ".log")).write_text(result.pop("output"))
            report[step] = result
            (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")
            print((args.output / (step + ".log")).read_text(), end="", flush=True)
            if result["exit_code"]:
                return result["exit_code"]
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
