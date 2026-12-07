"""Exercise build.cmd's progress output with a local, deliberately slow dependency."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


REPO = Path(__file__).resolve().parents[1]


@unittest.skipUnless(os.name == "nt", "build.cmd requires Windows")
class BuildProgressTest(unittest.TestCase):
    def test_silent_dependency_reports_progress_before_it_finishes(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "scripts").mkdir()
            for file in ("build.cmd", "CMakePresets.json", "scripts/build.ps1"):
                shutil.copy2(REPO / file, root / file)
            (root / "pnpm.cmd").write_text("@exit /b 0\n")
            (root / "CMakeLists.txt").write_text(
                """cmake_minimum_required(VERSION 3.24)
project(progress_test NONE)
include(FetchContent)
FetchContent_Declare(local_probe DOWNLOAD_COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/wait.cmake")
FetchContent_MakeAvailable(local_probe)
"""
            )
            (root / "wait.cmake").write_text(
                """message(STATUS "probe wait started")
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 13)
message(FATAL_ERROR "probe wait finished")
"""
            )
            env = os.environ.copy()
            env["PATH"] = str(root) + os.pathsep + env["PATH"]
            result = subprocess.run(
                [os.environ["COMSPEC"], "/d", "/c", "build.cmd", "-GatewayOnly"],
                cwd=root, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                encoding="utf-8", errors="replace", timeout=60,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("probe wait finished", result.stdout)
            self.assertRegex(
                result.stdout,
                r"(?s)probe wait started.*?\[\d+s elapsed\] Configuring native build.*?probe wait finished",
            )
            self.assertNotIn("Build complete.", result.stdout)


if __name__ == "__main__":
    unittest.main()
