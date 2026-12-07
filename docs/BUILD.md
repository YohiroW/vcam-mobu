# Build and package on Windows

Run commands from the repository root. For the packaged install, follow the [quick start](../README.md#how-to-use).

## Build the gateway and plug-in

Double-click `build.cmd` in the repository root or run it from a terminal. It loads the Visual Studio x64 toolchain, installs HUD dependencies from the lockfile, then builds the HUD, gateway, launcher, CEF helper and MotionBuilder plug-in. The default MotionBuilder 2026 build writes native outputs to `build/` and the HUD bundle to `hud/dist/`.

Install PowerShell 7.2 or later, Visual Studio 2026 or Build Tools with the x64 C++ toolchain and Windows SDK, CMake 3.25 or later, Ninja, Git, Perl, Python 3, Node.js, and the pnpm version pinned in `hud/package.json`. Visual Studio's CMake tools component can provide CMake and Ninja. The default plug-in build expects the MotionBuilder 2026 OpenReality SDK. The first build fetches dependencies, including the CEF runtime. The console shows dependency download and extraction steps. When a step is silent for 10 seconds, it prints the current stage and elapsed time, repeating every 10 seconds while the step stays silent.

```powershell
.\build.cmd -Test
.\build.cmd -MobuSdkDir 'D:\Autodesk\MotionBuilder\MotionBuilder 2026\OpenRealitySDK'
.\build.cmd -GatewayOnly
```

`-Test` runs the HUD suite and CTest. `-GatewayOnly` skips the MotionBuilder SDK and writes to `build-gateway/`. Use `-CefRoot` to point to a matching pre-extracted CEF distribution. Running without arguments pauses at the end so the result stays visible when launched from Explorer.

For a manual gateway build, build the HUD bundle first. Then run the CMake commands below in a Visual Studio x64 developer prompt. [HUD preview and build](#hud-preview-and-build)

```bat
cmake --preset windows-relwithdebinfo -DVCAM_ENABLE_CEF_HUD=ON
cmake --build --preset windows-relwithdebinfo
ctest --test-dir build --output-on-failure
```

| CMake option | Default | Purpose |
|---|---|---|
| `VCAM_ENABLE_CEF_HUD` | `ON` | Builds the CEF renderer and stages its runtime and `vcam_hud_helper.exe` beside the gateway. Set to `OFF` for a video-only build. |
| `VCAM_CEF_ROOT` | Empty | Set to the root of a pre-extracted matching CEF 156 Windows x64 distribution. An empty value fetches the pinned distribution. |
| `VCAM_BUILD_MOBU_PLUGIN` | `OFF` | Builds the native device against the release selected by `MOBU_SDK_DIR`. |
| `MOBU_VERSION` | From the SDK, or 2026 for discovery | Selects the MotionBuilder SDK to find and checks the release when an explicit SDK is supplied. |

## HUD preview and build

Run these from the repository root. The dev server prints its preview address. Open **MOCK** to try the 4:3 tablet, wide tablet, 16:9 monitor or ultra-wide phone presets. The tablet layout covers aspect ratios through 1.65, including 16:10. The outline gear shows where Unreal VCam places its native Settings button. Stop the dev server with Ctrl+C before continuing in the same shell.

```sh
pnpm --dir hud install --frozen-lockfile
pnpm --dir hud dev
pnpm --dir hud build
pnpm --dir hud test
```

The gateway and the CEF tests load `hud/dist/` directly. Rebuild the bundle after editing the HUD.

## Build and install the MotionBuilder device

The 2024, 2025 and 2026.1 devices have passed the offline host regression in their respective `mobupy` runtimes. The 2027 build and installation paths are implemented. Compilation with the 2027 SDK and loading in that host are still pending.

Build a separate DLL for each host year with its Windows x64 OpenRealitySDK. A build machine only needs the SDK's `include` and `lib/x64` directories. Autodesk supplies the SDK with each MotionBuilder release. [Autodesk MotionBuilder SDK](https://aps.autodesk.com/developer/overview/motionbuilder)

Run the command for your host, or repeat it for each year. It searches the installed host and the repository's `.cache/motionbuilder/<year>/OpenRealitySDK` directory. Use `-MobuSdkDir` for SDKs stored elsewhere.

```powershell
.\build.cmd -MobuVersion 2025
.\build.cmd -MobuVersion 2024 -MobuSdkDir 'D:\SDKs\MotionBuilder 2024\OpenRealitySDK'
```

To add only the device DLL to an existing gateway release, use a Visual Studio x64 developer prompt. For example, these commands build the 2024 device using its installed SDK.

```bat
cmake -S . -B build-2024 -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DVCAM_ENABLE_CEF_HUD=OFF -DVCAM_BUILD_MOBU_PLUGIN=ON -DMOBU_VERSION=2024
cmake --build build-2024 --target or_vcam_mobu
```

The DLL is written to `plugins\motionbuilder\or_vcam_mobu.dll` under `build-2024`, `build-2025`, `build` (2026) or `build-2027`. The gateway and HUD are shared across host versions. The destination machine needs the Microsoft x64 Visual C++ runtime for the build toolchain. With `VCAM_BUILD_MOBU_PLUGIN=OFF`, the gateway and GL tests build independently of the Autodesk SDK.

To verify a DLL in its host, run `bin\x64\mobupy.exe tests\test_mobu_device.py` with that release's plug-in on its search path. The script exercises device creation, animation curves and FBX persistence in a fresh scene. Running it from MotionBuilder's Python Editor also exercises live camera binding.

Close MotionBuilder before deployment. The installer defaults to the 2026 installation's `bin\x64\plugins` folder. Select a release with `-MobuVersion`. Use `-MobuDir` or `-BuildDir` to override its host or build location.

```powershell
.\scripts\install_mobu_plugin.ps1 -WhatIf
.\scripts\install_mobu_plugin.ps1 -BuildDir .\build
```

The installer accepts `-MobuVersion 2024|2025|2026|2027|All`, `-Mode UserEnv|System`, `-PluginDir` for a matching DLL directory, and `-Uninstall`. Use `-MobuVersion All -Mode System` for side-by-side installations. It checks for a matching DLL for every detected host before copying any files. UserEnv installs in `%LOCALAPPDATA%\UnrealVCam\MotionBuilder<version>` and manages that directory in the user's shared `MOTIONBUILDER_PLUGIN_PATH`. Preview changes with `-DryRun` or `-WhatIf`. To upgrade a conflicting DLL, close the host, uninstall the old version in the same mode, then install the replacement.

```powershell
.\scripts\install_mobu_plugin.ps1 -MobuVersion 2026 -Mode UserEnv -DryRun
.\scripts\install_mobu_plugin.ps1 -MobuVersion 2026 -Mode UserEnv
.\scripts\install_mobu_plugin.ps1 -MobuVersion 2026 -Mode UserEnv -Uninstall
```

For an external plugin directory, set the search path in the shell that starts MotionBuilder. The SDK also supports adding the directory under **Settings → Preferences → SDK**. For a development install, `-Symlink` points to the build output and `-IncludePdb` includes debug symbols. On Windows, creating symlinks can require Developer Mode or elevation. The installer refuses conflicting files. Adjust the executable path below if MotionBuilder is installed elsewhere.

```powershell
$pluginDir = Join-Path $env:LOCALAPPDATA 'UnrealVCam\MotionBuilder2026'
.\scripts\install_mobu_plugin.ps1 -TargetDir $pluginDir -Symlink -IncludePdb
$env:MOTIONBUILDER_PLUGIN_PATH = (@($pluginDir, $env:MOTIONBUILDER_PLUGIN_PATH) | Where-Object { $_ }) -join ';'
& 'C:\Program Files\Autodesk\MotionBuilder 2026\bin\x64\motionbuilder.exe'
```

## Build a release ZIP

Build the host versions you want to distribute, then run the packager from the repository root in PowerShell 7.2 or later. For example, after `.\build.cmd -MobuVersion 2025`, this command creates a ZIP for MotionBuilder 2025 under `dist/`.

```powershell
.\scripts\package_release.ps1 -BuildDir .\build-2025 -MobuVersions 2025 -SmokeTest
```

If you built all three versions offered by the launcher, package them together with this command.

```powershell
.\scripts\package_release.ps1 -Version 0.1.0 -MobuVersions 2024,2025,2026 -SmokeTest
```

Omit `-MobuVersions` to package the available builds. Use `-BuildDir` for the gateway/launcher build, `-HudDistDir` for the HUD, and `-Mobu2024PluginDir`, `-Mobu2025PluginDir`, `-Mobu2026PluginDir` or `-Mobu2027PluginDir` for DLLs built elsewhere. Each DLL goes into its own `plugins/mobu<year>/` folder. The extracted folder and ZIP under `dist/` (or `-OutDir`) include a list of the packaged years and SHA-256 checksums. The smoke test previews installation for every included DLL, runs the packaged HUD and gateway stop-event checks, and verifies the ZIP.

The packager copies the project's `LICENSE`, `THIRD_PARTY_NOTICES.txt`, the license files from the native dependency sources used by CMake, and the license report from the compiled HUD. When upgrading libdatachannel or libjuice, update the corresponding source links in `THIRD_PARTY_NOTICES.txt`.
