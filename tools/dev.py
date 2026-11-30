#!/usr/bin/env python3
"""中文：隔离项目的 IDF 构建与宿主回归环境。/ English: Isolate project IDF builds and host regressions."""
import argparse
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import sys

from run_reader_baseline import run

ROOT = Path(__file__).resolve().parents[1]
IDF_COMMIT = "fff9895c82d744c7237be8847347bdd1b07c6643"


def command_output(command, env=None):
    result = run(command, env if env is not None else os.environ.copy(), timeout=30)
    if result["exit_code"]:
        raise subprocess.CalledProcessError(result["exit_code"], command, output=result["output"])
    return result["output"].strip()


def configuration():
    home = Path.home()
    tools = Path(os.environ.get("IDF_TOOLS_PATH", home / ".espressif"))
    return {
        "idf": Path(os.environ.get("MOGO_IDF_PATH", home / "esp/esp-idf-v6.1")).expanduser(),
        "python_env": Path(os.environ.get("MOGO_PYTHON_ENV", tools / "python_env/idf6.1_py3.13_env")).expanduser(),
        "tools": tools.expanduser(),
        "developer": Path(os.environ.get("MOGO_DEVELOPER_DIR", "/Library/Developer/CommandLineTools")).expanduser(),
    }


def clean_environment():
    env = os.environ.copy()
    prefixes = [value for key, value in env.items() if key.startswith("CONDA_PREFIX") and value]
    for key in ("PYTHONHOME", "PYTHONPATH", "VIRTUAL_ENV", "CC", "CXX", "SDKROOT", "CFLAGS", "CXXFLAGS", "LDFLAGS"):
        env.pop(key, None)
    env["PYTHONNOUSERSITE"] = "1"
    for key in ("PATH", "CMAKE_PREFIX_PATH", "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "LIBRARY_PATH", "PKG_CONFIG_PATH"):
        if key in env:
            env[key] = os.pathsep.join(value for value in env[key].split(os.pathsep)
                if value and "conda" not in value.lower() and "miniforge" not in value.lower()
                and not any(value == prefix or value.startswith(prefix + os.sep) for prefix in prefixes))
    env["IDF_TARGET"] = "esp32s31"
    return env


def environment(config, host=False):
    env = clean_environment()
    idf, python_env = config["idf"], config["python_env"]
    python = python_env / "bin/python"
    if command_output(["git", "-C", str(idf), "rev-parse", "HEAD"], env) != IDF_COMMIT:
        raise RuntimeError("ESP-IDF must be the pinned v6.1 release: " + IDF_COMMIT)
    version = command_output([str(python), "-c", "import sys; print('.'.join(map(str,sys.version_info[:3])))"], env)
    if not version.startswith("3.13."):
        raise RuntimeError("The project requires Python 3.13, found " + version)
    # 不让 Conda 的 Python/CMake/Ninja 越过专用环境。/ Keep Conda tools out of the project environment.
    paths = [str(python_env / "bin"), "/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin"]
    paths.extend(p for p in env.get("PATH", "").split(os.pathsep) if p and "conda" not in p.lower())
    env.update(IDF_PATH=str(idf), IDF_TOOLS_PATH=str(config["tools"]),
               IDF_PYTHON_ENV_PATH=str(python_env), PATH=os.pathsep.join(dict.fromkeys(paths)))
    raw = command_output(["bash", "-c", 'set -e; . "$IDF_PATH/export.sh" >/dev/null; printf "__MOGO_ENV__\\0"; env -0'], env)
    env = dict(item.split("=", 1) for item in raw.split("__MOGO_ENV__\0", 1)[1].split("\0") if item)
    if host and platform.system() == "Darwin":
        developer = config["developer"]
        clang = developer / "usr/bin/clang"
        if not clang.is_file():
            raise RuntimeError("Command Line Tools missing: " + str(clang) +
                               "; install CLT or set MOGO_DEVELOPER_DIR to a CLT installation")
        env.update(DEVELOPER_DIR=str(developer), CC=str(clang), CXX=str(developer / "usr/bin/clang++"))
        env["SDKROOT"] = command_output(["xcrun", "--show-sdk-path"], env)
    return env


def doctor(config):
    report = {"platform": platform.platform(), "target": "esp32s31", "errors": [],
              "configured": {key: str(value) for key, value in config.items()}}
    try:
        env = environment(config, host=True)
        python = str(config["python_env"] / "bin/python")
        checks = {
            "idf": [python, str(config["idf"] / "tools/idf.py"), "--version"],
            "python": [python, "--version"],
            "host_compiler": shlex.split(env.get("CC", "cc")) + ["--version"],
            "firmware_compiler": ["riscv32-esp-elf-gcc", "--version"],
            "cmake": ["cmake", "--version"], "ninja": ["ninja", "--version"],
            "idf_tools": [python, str(config["idf"] / "tools/idf_tools.py"), "check"],
            "host_python_packages": [python, "-c", "import PIL,fontTools,opencc; print('Pillow='+PIL.__version__+' fonttools='+fontTools.__version__)"],
            "node": ["node", "--version"], "libpng": ["pkg-config", "--modversion", "libpng"],
            "openssl": ["pkg-config", "--modversion", "openssl"],
        }
        if platform.system() == "Darwin":
            checks["sdk"] = ["xcrun", "--show-sdk-version"]
            checks["clt_package"] = ["pkgutil", "--pkg-info", "com.apple.pkg.CLTools_Executables"]
        for name, command in checks.items():
            try:
                report[name] = command_output(command, env)
            except (OSError, subprocess.CalledProcessError) as error:
                report["errors"].append(name + ": " + str(error) + "\n" + str(getattr(error, "output", "")))
        # 与回归使用同一个探针，保留 sanitizer。/ Use the regression probe without disabling sanitizers.
        if not report["errors"]:
            probe = "import tempfile; from pathlib import Path; from run_reader_baseline import toolchain; " \
                    "d=tempfile.TemporaryDirectory(prefix='mogo-doctor-'); toolchain(Path(d.name)); print('ASan/UBSan: PASS')"
            report["sanitizer"] = command_output([python, "-c", probe], dict(env, PYTHONPATH=str(ROOT / "tools")))
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        report["errors"].append(str(error) + "\n" + str(getattr(error, "output", "")))
    destination = ROOT / "build/environment/doctor.json"
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return int(bool(report["errors"]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("doctor", "build", "test"))
    parser.add_argument("arguments", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    config = configuration()
    if args.action == "doctor":
        return doctor(config)
    try:
        env = environment(config, host=args.action == "test")
        python = str(config["python_env"] / "bin/python")
        if args.action == "test":
            command = [python, str(ROOT / "tools/run_reader_baseline.py")] + args.arguments
        else:
            # 独立 sdkconfig 防止旧目标和旧 defaults 混入。/ Isolate sdkconfig from old targets/defaults.
            build = ROOT / "build/dev"
            build.mkdir(parents=True, exist_ok=True)
            base = [python, str(config["idf"] / "tools/idf.py"), "--preview", "-B", str(build),
                    "-DIDF_TARGET=esp32s31", "-DSDKCONFIG=" + str(build / "sdkconfig")]
            command = base + (args.arguments or ["build"])
        print("+ " + shlex.join(command), flush=True)
        return subprocess.call(command, cwd=ROOT, env=env)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print("environment: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
