"""Exercise build progress and the CEF archive download with offline fixtures."""

import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest


REPO = Path(__file__).resolve().parents[1]


@unittest.skipUnless(os.name == "nt", "build.cmd requires Windows")
class BuildProgressTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="vcam build ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "scripts").mkdir()
        for file in ("build.cmd", "CMakePresets.json", "scripts/build.ps1"):
            shutil.copy2(REPO / file, self.root / file)
        (self.root / "pnpm.cmd").write_text("@exit /b 0\n")

    def run_build(self, configure):
        (self.root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.24)\nproject(progress_test NONE)\n" + configure
        )
        env = os.environ.copy()
        env["PATH"] = str(self.root) + os.pathsep + env["PATH"]
        return subprocess.run(
            [env["COMSPEC"], "/d", "/c", "build.cmd", "-GatewayOnly"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            encoding="utf-8", errors="replace", timeout=60,
        )

    def test_silent_dependency_reports_progress_before_it_finishes(self):
        (self.root / "wait.cmake").write_text(
            """message(STATUS "probe wait started")
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 13)
message(FATAL_ERROR "probe wait finished")
"""
        )
        result = self.run_build(
            """include(FetchContent)
FetchContent_Declare(local_probe DOWNLOAD_COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/wait.cmake")
FetchContent_MakeAvailable(local_probe)
"""
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("probe wait finished", result.stdout)
        self.assertRegex(
            result.stdout,
            r"(?s)probe wait started.*?\[\d+s elapsed\] Configuring native build.*?probe wait finished",
        )
        self.assertNotIn("Build complete.", result.stdout)
        self.assertIn(f"Build FAILED (exit code {result.returncode})", result.stdout)

    def test_active_output_suppresses_idle_heartbeat(self):
        result = self.run_build(
            """foreach(tick RANGE 1 6)
  message(STATUS "active configure tick ${tick}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 2)
endforeach()
"""
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("active configure tick 6", result.stdout)
        self.assertNotRegex(result.stdout, r"\[\d+s elapsed\]")
        self.assertEqual(result.stdout.count("==> Done ("), 4)
        self.assertIn("Build complete.", result.stdout)
        self.assertNotIn("Build FAILED", result.stdout)

    def test_carriage_returns_on_stderr_keep_partial_line_ahead_of_completion(self):
        (self.root / "pnpm.cmd").write_text(
            '@echo off\nif "%~3"=="build" "' + sys.executable + '" progress.py\nexit /b %errorlevel%\n'
        )
        (self.root / "progress.py").write_text(
            "import sys, time\n"
            "for tick in range(6):\n"
            "    print(f'\\rprogress {tick}', file=sys.stderr, end='', flush=True)\n"
            "    time.sleep(2)\n"
            "print(' finished', file=sys.stderr, end='')\n"
        )
        result = self.run_build("")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertNotRegex(result.stdout, r"\[\d+s elapsed\]")
        self.assertRegex(result.stdout, r"progress 5 finished\n==> Done \(\d+s\): Building the Web HUD")


class CefDownloadTest(unittest.TestCase):
    def test_cef_archive_download_uses_clean_progress_and_caches(self):
        payload = b"CEF download fixture\n" * 8192
        sha1 = hashlib.sha1(payload).hexdigest()
        requests = []

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                requests.append(self.path)
                if self.path == "/error":
                    self.send_error(500)
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.addCleanup(server.server_close)
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(server.shutdown)
        url = f"http://127.0.0.1:{server.server_port}/cef.tar.xz"
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            script = root / "download.cmake"
            helper = REPO / "cmake/FetchCefDownload.cmake"
            script.write_text(
                'cmake_minimum_required(VERSION 3.24)\n'
                f'include("{helper.as_posix()}")\n'
                'vcam_ensure_cef_archive("${url}" "${sha1}" "${CMAKE_CURRENT_LIST_DIR}/deps" "cef_minimal.tar.xz")\n'
            )
            deps = root / "deps"
            archive = deps / "cef_minimal.tar.xz"
            part = deps / "cef_minimal.tar.xz.part"

            def download(address=url, digest=sha1):
                requests.clear()
                return subprocess.run(
                    ["cmake", f"-Durl={address}", f"-Dsha1={digest}", "-P", script],
                    cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    encoding="utf-8", errors="replace", timeout=45,
                )

            fresh = download()
            self.assertEqual(fresh.returncode, 0, fresh.stdout)
            self.assertIn("100.0%", fresh.stdout)
            self.assertIn("CEF archive downloaded and verified (100%", fresh.stdout)
            self.assertNotIn("-- [download ", fresh.stdout)
            self.assertEqual(requests, ["/cef.tar.xz"])
            self.assertEqual(archive.read_bytes(), payload)
            self.assertFalse(part.exists())

            cached = download()
            self.assertEqual(cached.returncode, 0, cached.stdout)
            self.assertIn("Using cached CEF archive", cached.stdout)
            self.assertEqual(requests, [])

            archive.unlink()
            find_cef = deps / "vcam_cef-src/cmake/FindCEF.cmake"
            find_cef.parent.mkdir(parents=True)
            find_cef.touch()
            stamp = deps / "vcam_cef-subbuild/vcam_cef-populate-prefix/src/vcam_cef-populate-stamp"
            stamp.mkdir(parents=True)
            (stamp / "vcam_cef-populate-done").touch()
            (stamp / "vcam_cef-populate-urlinfo.txt").write_text(f"url(s)={url}\nhash=SHA1={sha1}\n")
            populated = download()
            self.assertEqual(populated.returncode, 0, populated.stdout)
            self.assertEqual(requests, [])
            self.assertFalse(archive.exists())

            archive.write_bytes(b"damaged cache")
            part.write_bytes(b"interrupted download")
            mismatched = download(digest="0" * 40)
            self.assertNotEqual(mismatched.returncode, 0)
            self.assertIn("SHA1 mismatch for downloaded CEF archive", mismatched.stdout)
            self.assertEqual(requests, ["/cef.tar.xz"])
            self.assertFalse(archive.exists())
            self.assertFalse(part.exists())

            failed = download(address=f"http://127.0.0.1:{server.server_port}/error")
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn("Failed to download CEF archive", failed.stdout)
            self.assertTrue(requests)
            self.assertFalse(archive.exists())
            self.assertFalse(part.exists())


if __name__ == "__main__":
    unittest.main()
