"""Exercise Windows plug-in installation and release packaging in temporary directories."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import zipfile


REPO = Path(__file__).resolve().parents[1]
DLL = "or_vcam_mobu.dll"


@unittest.skipUnless(os.name == "nt", "the launcher uses Windows PowerShell")
class MobuInstallTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        scripts = self.root / "scripts"
        scripts.mkdir()
        for name in ("install_mobu_plugin.ps1", "mobu_versions.ps1"):
            shutil.copyfile(REPO / "scripts" / name, scripts / name)
        self.script = scripts / "install_mobu_plugin.ps1"
        self.target = self.root / "target"

    def plugin(self, folder, year):
        path = self.root / folder / DLL
        path.parent.mkdir(parents=True, exist_ok=True)
        # Only SDK namespace detection and file copying are under test here.
        path.write_bytes(f"fixture @ORSDK{year}@@".encode("ascii"))
        return path

    def install(self, *args):
        return subprocess.run(
            ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
             str(self.script), "-TargetDir", str(self.target), *args],
            capture_output=True, timeout=20,
        )

    def test_development_builds(self):
        for year in ("2024", "2025", "2026", "2027"):
            folder = "build" if year == "2026" else f"build-{year}"
            source = self.plugin(Path(folder) / "plugins/motionbuilder", year)
            with self.subTest(year=year):
                result = self.install("-MobuVersion", year)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual((self.target / DLL).read_bytes(), source.read_bytes())
                result = self.install("-MobuVersion", year, "-Uninstall")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertFalse((self.target / DLL).exists())

    def test_partial_package_and_mismatched_dll(self):
        self.plugin("plugins/mobu2027", "2027")
        result = self.install("-MobuVersion", "2027", "-DryRun")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.target.exists())
        result = self.install("-MobuVersion", "2025")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"mobu2025", result.stderr)
        self.plugin("plugins/mobu2025", "2027")
        result = self.install("-MobuVersion", "2025")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"built for MotionBuilder 2027", result.stderr)
        self.assertFalse(self.target.exists())

    def test_custom_build_directory_without_a_version(self):
        build = self.root / "custom build"
        source = self.plugin(build / "plugins/motionbuilder", "2025")
        result = self.install("-BuildDir", str(build))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.target / DLL).read_bytes(), source.read_bytes())

    def test_all_checks_every_host_before_copying(self):
        years = ("2024", "2025", "2026", "2027")
        for year in years:
            (self.root / f"Autodesk/MotionBuilder {year}").mkdir(parents=True)
            if year != "2027":
                self.plugin(f"plugins/mobu{year}", year)

        # Shadow machine-wide discovery only inside the child process.
        env = dict(os.environ, VCAM_HOSTS_TEST=str(self.root / "Autodesk"), VCAM_INSTALL_TEST=str(self.script))
        # Let Windows PowerShell load its own modules when the tests run from PowerShell 7.
        env.pop("PSMODULEPATH", None)
        command = ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                   "$env:MOTIONBUILDER_DIR = $null; "
                   "function Get-ItemProperty { param($LiteralPath, $ErrorAction) "
                   "$year = Split-Path $LiteralPath -Leaf; "
                   "@{ InstallPath = Join-Path $env:VCAM_HOSTS_TEST \"MotionBuilder $year\" } }; "
                   "& $env:VCAM_INSTALL_TEST -MobuVersion All -Mode System"]
        result = subprocess.run(command, capture_output=True, env=env, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"mobu2027", result.stderr)
        self.assertFalse(list((self.root / "Autodesk").rglob(DLL)))

        launcher_command = [*command[:-1], command[-1] + " -MaxAutoDetectYear 2026"]
        result = subprocess.run(launcher_command, capture_output=True, env=env, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        for year in years:
            target = self.root / f"Autodesk/MotionBuilder {year}/bin/x64/plugins" / DLL
            self.assertEqual(target.exists(), year != "2027", year)

        self.plugin("plugins/mobu2027", "2027")
        result = subprocess.run(command, capture_output=True, env=env, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        for year in years:
            target = self.root / f"Autodesk/MotionBuilder {year}/bin/x64/plugins" / DLL
            self.assertEqual(target.read_bytes(), (self.root / f"plugins/mobu{year}" / DLL).read_bytes())

        launcher_command[-1] += " -Uninstall"
        result = subprocess.run(launcher_command, capture_output=True, env=env, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        for year in years:
            target = self.root / f"Autodesk/MotionBuilder {year}/bin/x64/plugins" / DLL
            self.assertEqual(target.exists(), year == "2027", year)

    @unittest.skipUnless(shutil.which("pwsh"), "release packaging requires PowerShell 7")
    def test_package_labels_each_sdk_and_keeps_the_last_good_zip(self):
        scripts = self.root / "scripts"
        for name in ("package_release.ps1", "configure_firewall.ps1"):
            shutil.copyfile(REPO / "scripts" / name, scripts / name)
        years = ("2024", "2025", "2026", "2027")
        for year in years:
            folder = "build" if year == "2026" else f"build-{year}"
            self.plugin(Path(folder) / "plugins/motionbuilder", year)

        build = self.root / "build-2025"
        gateway = build / "gateway"
        (gateway / "locales").mkdir(parents=True)
        runtime = ("vcam_launcher.exe vcam_gateway.exe vcam_hud_helper.exe libcef.dll chrome_elf.dll "
                   "d3dcompiler_47.dll dxcompiler.dll vk_swiftshader.dll vk_swiftshader_icd.json vulkan-1.dll "
                   "icudtl.dat v8_context_snapshot.bin chrome_100_percent.pak chrome_200_percent.pak "
                   "resources.pak locales/en-US.pak")
        for name in runtime.split():
            (gateway / name).write_bytes(b"fixture")
        hud = self.root / "hud"
        hud.mkdir()
        (hud / "index.html").write_text("<html></html>")
        package = ["pwsh", "-NoProfile", "-File", str(scripts / "package_release.ps1"),
                   "-BuildDir", str(build), "-HudDistDir", str(hud), "-OutDir", str(self.root / "dist")]
        result = subprocess.run(package, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        archive_path, = (self.root / "dist").glob("*.zip")
        with zipfile.ZipFile(archive_path) as archive:
            prefix = archive_path.stem
            self.assertIn(b"2024, 2025, 2026, 2027", archive.read(f"{prefix}/README.txt"))
            for year in years:
                self.assertEqual(archive.read(f"{prefix}/plugins/mobu{year}/{DLL}"),
                                 f"fixture @ORSDK{year}@@".encode("ascii"))

        previous = archive_path.read_bytes()
        self.plugin("build-2027/plugins/motionbuilder", "2025")
        result = subprocess.run(package, capture_output=True, timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(archive_path.read_bytes(), previous)

        # Older manual builds could put any SDK's DLL in the default build/ tree.
        shutil.copytree(gateway, self.root / "build/gateway")
        self.plugin("build/plugins/motionbuilder", "2025")
        (self.root / f"build-2027/plugins/motionbuilder/{DLL}").unlink()
        package[package.index("-BuildDir") + 1] = str(self.root / "build")
        result = subprocess.run(package, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        with zipfile.ZipFile(archive_path) as archive:
            self.assertIn(b"2024, 2025.", archive.read(f"{prefix}/README.txt"))
            self.assertNotIn(f"{prefix}/plugins/mobu2026/{DLL}", archive.namelist())


if __name__ == "__main__":
    unittest.main()
