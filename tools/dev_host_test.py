#!/usr/bin/env python3
"""中文：验证环境隔离及回归超时会保留日志。/ English: Verify environment isolation and timeout diagnostics."""
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

import dev
from run_reader_baseline import run


class DevelopmentToolsTest(unittest.TestCase):
    def test_project_defaults_do_not_follow_legacy_idf(self):
        with patch.dict(os.environ, {"IDF_PATH": "/old-idf"}, clear=True):
            config = dev.configuration()
            self.assertEqual(config["idf"], Path.home() / "esp/esp-idf-v6.1")
            self.assertEqual(config["python_env"].name, "idf6.1_py3.13_env")

    def test_reject_wrong_idf_before_export(self):
        with patch.object(dev, "command_output", return_value="wrong-commit"), patch.object(subprocess, "check_output") as export:
            with self.assertRaisesRegex(RuntimeError, "pinned v6.1"):
                dev.environment(dev.configuration())
            export.assert_not_called()

    def test_old_target_and_conda_search_paths_are_isolated(self):
        with patch.dict(os.environ, {"IDF_TARGET": "esp32s3", "CONDA_PREFIX": "/custom/python",
                "PYTHONHOME": "/custom/python", "PYTHONPATH": "/custom/python/site",
                "CPATH": "/custom/python/include:/safe/include", "PATH": "/custom/python/bin:/usr/bin"}, clear=True):
            env = dev.clean_environment()
        self.assertEqual(env["IDF_TARGET"], "esp32s31")
        self.assertNotIn("PYTHONHOME", env)
        self.assertNotIn("PYTHONPATH", env)
        self.assertEqual(env["CPATH"], "/safe/include")
        self.assertEqual(env["PATH"], "/usr/bin")

    def test_silence_timeout_retains_output(self):
        result = run([sys.executable, "-u", "-c", "import time; print('started'); time.sleep(5)"],
                     os.environ.copy(), timeout=3, silence_timeout=0.2)
        self.assertEqual(result["exit_code"], 124)
        self.assertIn("started", result["output"])
        self.assertIn("TIMEOUT (silence)", result["output"])
        self.assertLess(result["seconds"], 2)

    def test_closed_output_still_obeys_silence_deadline(self):
        result = run([sys.executable, "-c", "import os,time; os.close(1); os.close(2); time.sleep(5)"],
                     os.environ.copy(), timeout=3, silence_timeout=0.2)
        self.assertEqual(result["exit_code"], 124)
        self.assertIn("TIMEOUT (silence)", result["output"])
        self.assertLess(result["seconds"], 2)

    def test_output_resets_silence_deadline_but_not_total_deadline(self):
        result = run([sys.executable, "-u", "-c", "import time\nwhile True:\n print('tick'); time.sleep(.03)"],
                     os.environ.copy(), timeout=0.3, silence_timeout=0.15)
        self.assertEqual(result["exit_code"], 124)
        self.assertIn("TIMEOUT (total)", result["output"])
        self.assertGreater(result["output"].count("tick"), 2)

    def test_exit_and_unicode_are_preserved(self):
        result = run([sys.executable, "-c", "import sys; print('测试'); sys.exit(7)"], os.environ.copy(), 3)
        self.assertEqual(result["exit_code"], 7)
        self.assertIn("测试", result["output"])


if __name__ == "__main__":
    unittest.main()
