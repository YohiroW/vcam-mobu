# unreal_vcam_mobu

Standalone C++20 Virtual Camera Gateway enabling the official iOS/Android **Unreal VCam** app to connect directly to non-Unreal DCCs, starting with **Autodesk MotionBuilder 2024–2026** on Windows x64.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the full architecture and audited wire protocol reference.

Stage 4 is complete. It covers reconnect resilience (4A), multi-device control policies (4B), MotionBuilder curve cleanup and Undo (4C), and the packaged launcher and distribution tools (4D).

## Run the Windows release

1. Extract the entire `UnrealVCam-Mobu-<version>-win64.zip` to a permanent folder. Start `vcam_launcher.exe`. The target PC needs the x64 Microsoft Visual C++ runtime.
2. Close MotionBuilder, select **2024**, **2025**, **2026**, or **All installed** in the launcher, and click **Install MoBu Plugin**. **All installed** checks those three versions. **UserEnv (No Admin)** installs under your user profile. Sign out and back in so new programs inherit the plug-in path. **System** installs into the selected host's plug-in directory and may prompt for elevation. Use System for side-by-side hosts because the user plug-in search path is shared across versions. The packaged `README.txt` lists the included SDK builds.
3. Choose a fixed **WS port** and click **Configure Windows Firewall**. Approve the elevation prompt. Click **Start Gateway**. Select the LAN address on the same subnet as the phone and use **Copy IP:Port** for manual connection.
4. In MotionBuilder, add the **Unreal VCam** device, bind a camera and enable **Online** and **Live**. Open **Unreal VCam** on the iPhone or iPad and choose the friendly name.

The launcher displays the active encoder, DCC capture, connected clients, viewers and operator. Minimize to keep it in the notification area. Double-click its icon to restore it or right-click for Start, Stop and Exit. **Stop Gateway** and **Exit** request a clean shutdown. An unexpected exit retries after 1, 2, then 5 seconds when auto-restart is enabled. **Open Log Folder** opens the directory containing `gateway.log`. The launcher saves its settings to `%LOCALAPPDATA%\UnrealVCam\launcher_config.json` and appends gateway output to `logs\gateway.log` under the same directory.

## Project Structure

- `gateway/` — Standalone C++20 VCam Gateway (`vcam_core` library + `vcam_gateway.exe`)
  - UDP Multicast Discovery (`230.0.0.3:6667`)
  - WebSocket Signalling & WebRTC (`libdatachannel` + `MbedTLS`)
  - DataChannel Protocol & Session State (`ARKitTransform`, `Touch*`, `Command`, `VCamStringPromptResponse`)
  - D3D11 Animated Test Pattern & Cross-Vendor Media Foundation H.264 MFT Encoder (`nvenc`, `amf`, `qsv`, `sw`)
- `common/` — `vcam_ipc` static library for loopback IPC, D3D11 frame sharing, pose filters and camera modifiers
- `launcher/` — Native C++20 Win32 tray launcher, gateway process supervision, settings and log telemetry
- `tests/` — Wire protocol, IPC, camera modifiers, WGL frame transport, responsive HUD layout, high-DPI touch and H.264 compositing/encoding tests
- `plugins/motionbuilder/` — Native OpenReality device and SDK-independent OpenGL frame bridge
- `cmake/` — CMake modules (`FindMbedTLS.cmake`) and MbedTLS user config bridging `FetchContent` dependencies
- `scripts/` — Build, plug-in installation, program-scoped Windows Firewall rules and Windows release packaging
- `hud/` — Vite, TypeScript and Preact Web HUD. CEF loads the built bundle offline at `vcam://hud/index.html`. The browser preview runs a mock host implementing the same [JSON Bridge v1](hud/docs/HUD_BRIDGE_SCHEMA.md).

## Build (Windows x64 + VS 2026 / MSVC + Ninja)

Double-click `build.cmd` in the repository root or run it from a terminal. It loads the Visual Studio x64 toolchain, installs HUD dependencies from the lockfile, then builds the HUD, gateway, launcher, CEF helper and MotionBuilder plug-in. Native outputs go to `build/` and the HUD bundle goes to `hud/dist/`.

Install PowerShell 7.2 or later, Visual Studio 2026 or Build Tools with the x64 C++ toolchain and Windows SDK, CMake 3.25 or later, Ninja, Git, Perl, Python 3, Node.js, and the pnpm version pinned in `hud/package.json`. Visual Studio's CMake tools component can provide CMake and Ninja. The default plug-in build expects the MotionBuilder 2026 OpenReality SDK. The first build fetches dependencies, including the CEF runtime. The console shows dependency download and extraction steps, and prints the current build stage and elapsed time every 10 seconds during long steps.

```powershell
.\build.cmd -Test
.\build.cmd -MobuSdkDir 'D:\Autodesk\MotionBuilder\MotionBuilder 2026\OpenRealitySDK'
.\build.cmd -GatewayOnly
```

`-Test` runs the HUD suite and CTest. `-GatewayOnly` skips the MotionBuilder SDK and writes to `build-gateway/`. Use `-CefRoot` to point to a matching pre-extracted CEF distribution. Running without arguments pauses at the end so the result stays visible when launched from Explorer.

For a manual build, build the HUD first using the commands in [Web HUD Preview & Build](#web-hud-preview--build). Then run these commands in a Visual Studio x64 developer prompt.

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

## Web HUD Preview & Build

Run these from the repository root. The dev server prints its preview address. Open **MOCK** to try the 4:3 tablet, wide tablet, 16:9 monitor or ultra-wide phone presets. The tablet layout covers aspect ratios through 1.65, including 16:10. The outline gear shows where Unreal VCam places its native Settings button. Stop the dev server with Ctrl+C before continuing in the same shell.

```sh
pnpm --dir hud install
pnpm --dir hud dev
pnpm --dir hud build
pnpm --dir hud test
```

The gateway and the CEF tests load `hud/dist/` directly. Rebuild the bundle after editing the HUD.

Open **VIEWFINDER → UI scale** to resize the controls from 0.75× to 1.50×. Tap **−** or **+** for 0.05× steps, or tap a preset. The initial scale is 1.00×. Both the Web HUD and the Win32 Launcher default to the Windows system language (`auto`, supporting English and Simplified Chinese) and can be switched manually under **VIEWFINDER → Language** or the Launcher's **Gateway Settings** tab. The gateway saves HUD adjustments to `%LOCALAPPDATA%\UnrealVCam\hud_prefs.json`. Browser previews also offer these controls under **MOCK** and remember them in browser storage. **MOCK → Reset** restores 1.00× and `auto`.

## Running the Gateway

```powershell
.\build\gateway\vcam_gateway.exe --port 8080 --name MobuVCam --encoder auto
```

### CLI Options

| Flag | Default | Description |
|---|---|---|
| `--port <port>` | `8080` | WebSocket signalling port |
| `--name <ascii>` | `MobuVCam` | Pure-ASCII discovery beacon friendly name |
| `--streamer <ascii>` | `MobuVCam` | WebRTC streamer ID shown to client |
| `--encoder <mode>` | `auto` | `auto`, `nvenc`, `amf`, `qsv`, `sw` |
| `--source <source>` | `auto` | `auto` switches between live frames and pattern, `mobu` waits for live frames, `pattern` always generates a pattern |
| `--no-hud` | HUD enabled | Streams video without the overlay. |
| `--hud-scale <scale>` | Saved preference or `1.00` | Sets the starting HUD scale for this run, from `0.75` to `1.50`. Subsequent adjustments in the HUD update the saved preference. |
| `--hud-lang <lang>` | Saved preference or `auto` | Sets the HUD language: `auto` (follow Windows UI language), `en`, or `zh-CN`. |
| `--hud-dir <path>` | Auto-detect | Directory containing the built HUD's `index.html` and assets. The gateway checks beside the executable and in the project layout. |
| `--hud-url <url>` | `vcam://hud/index.html` | Overrides the CEF entry URL, for example with a local Vite dev server. |
| `--control-policy <policy>` | `queue` | `queue` promotes waiting operators and permits forced takeover. `lock` queues requests until the operator leaves. `first-only` grants the first available claim and keeps no waitlist. |
| `--quality-policy <policy>` | `operator` | `operator` gives resize ownership to the current operator, falling back to the first connected device. `first` keeps resize ownership with the earliest connected device. |
| `--max-clients <n>` | `8` | Maximum concurrent clients. Use `0` for unlimited. |
| `--stop-event <name>` | Unset | A named Win32 manual-reset event. Signaling it shuts down the gateway and HUD helper when running without a console. |
| `--ipc-pose-port <port>` | `19850` | Loopback UDP pose destination |
| `--ipc-ctrl-port <port>` | `19851` | Loopback TCP NDJSON listener |
| `--frame-shm <name>` | `Local\UnrealVCamMobu_FrameCtrl_v1` | Named frame control mapping shared with the producer |
| `--width <px>` | `1280` | Initial video width (clamped to even dimensions) |
| `--height <px>` | `720` | Initial video height (clamped to even dimensions) |
| `--fps <fps>` | `60` | Target video frame rate |
| `--bitrate <bps>` | `10000000` | Target H.264 bitrate (bps) |
| `--duration <sec>` | `0` | Exit automatically after N seconds (`0` = run until Ctrl+C) |

## Connecting iPhone / iPad Unreal VCam App

1. Ensure your iOS device and Windows PC are on the same LAN subnet (e.g. `192.168.2.x`).
2. Preview the three program-scoped inbound firewall rules. Run the second command in an elevated PowerShell to apply them. Pass the configured signalling port. Reapply after moving the gateway or changing the port, or pass `-Remove` to uninstall the rules.
   ```powershell
   .\scripts\configure_firewall.ps1 -WsPort 8080 -DryRun
   .\scripts\configure_firewall.ps1 -WsPort 8080
   ```
3. Launch `vcam_gateway.exe` and open **Unreal VCam** on iPhone/iPad:
   - `MobuVCam` should appear automatically via LAN discovery, or connect manually to `<PC_LAN_IP>:8080`.
   - In `auto` mode you should see the live DCC viewport when a producer is publishing. The gateway streams an animated test pattern when the producer is absent or its last frame is older than 1.5 seconds.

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

## Use a live camera

1. Start `build\gateway\vcam_gateway.exe --source mobu --name MobuVCam --encoder auto`. Use the default IPC ports and frame mapping shown above.
2. In MotionBuilder, drag **Unreal VCam** from **Asset Browser → Templates → Devices** into the scene. Select the device in the Navigator and click **Create VCam Camera** to create and bind a free camera, or choose an existing **Target Camera**. **Auto Detach Interest** is on by default so the phone can drive rotation. Turn it off before selecting a camera whose Interest you want to keep. Enable **Online** and **Live** to see connection, stream, and pose telemetry.
3. **Auto** attempts to render the target camera at the requested resolution. If the renderer cannot retain the offscreen framebuffer, Auto captures the main viewport. Select the target camera in the viewer for matching framing in **MainViewport**. Forced **OffscreenCamera** reports a capture failure if the host cannot render there. **Force PBO/SHM** selects CPU readback for machines where the producer and gateway cannot share a D3D11 adapter.
4. Connect the iOS app to **MobuVCam** as described above. Move the phone and verify both the camera in MotionBuilder and the streamed image. Changes to the phone's requested resolution are applied on the control connection. The device width and height fields also accept manual overrides. The FPS field limits capture independently of the timeline rate.
5. Use the HUD on the connected device to operate the bound camera. MotionBuilder reports evaluated camera, modifier, take and transport changes back to the HUD.

| Control | Operation |
|---|---|
| Lens and filmback | The top-left **FOCAL** button shows the live focal length. Tap its chevron to expand the camera readouts, then tap a parameter to open its settings. Drag the left curved dial for focal length and the right dial for focus distance. The outer ring selects presets and the inner ring makes fine adjustments. **IRIS** reads and writes the bound camera's custom **VCam Aperture** f-stop property. Filmback travels over IPC in millimetres and converts to inches in the SDK. |
| HUD visibility | Tap the eye in the top-center status bar to hide the controls. Tap the eye at the top center to restore them. |
| Joysticks | Both sticks start visible. Tap **STICKS** on the bottom bar to hide or restore them. Drag the left stick to strafe and dolly, and the right stick to crane and pan. In **JOYSTICKS**, choose **LOCAL FLIGHT** to translate along the camera's orientation or **PLANAR** to travel relative to its heading. |
| Tracking | Press and hold **HOLD** to clutch, then release to resume. A quick tap locks the clutch and a second tap unlocks it. **ZERO** recenters position and heading. **KILL ROLL** levels the camera. **SCALE** adjusts translation per axis and stabilization. |
| Timeline and recording | Expand **TIMELINE** to scrub, step frames, jump to the ends, play, pause or toggle looping. Arm device recording in MotionBuilder and tap **REC** to record into the active take. Stop recording, disable **Live**, and scrub the take to inspect the camera curves. |
| Takes and bookmarks | Open **TAKES** to switch takes or create one. New take and bookmark names use the iPhone's native `StringPrompt`. In **BOOKMARKS**, save or recall a camera pose and lens settings, or step between bookmarks using the **BM** arrows. Saving the scene persists the bookmarks and current selection in the `.fbx`. |

## Clean recorded camera curves

In the device's **Curve Cleanup** panel, **AutoCleanupCurves** cleans the recorded interval when recording stops. **CleanupUnwrapEuler** is enabled by default. Enable **CleanupSmooth** to apply zero-phase smoothing over **CleanupSmoothWindow** seconds (default 0.06). Enable **CleanupReduceKeys** to simplify translation and rotation within **CleanupPosTolerance** (0.25 cm) and **CleanupRotTolerance** (0.15 degrees). Smoothing and reduction start disabled.

Use **Clean Last Rec** for the most recent recording or **Clean Full Take** for the camera's current take and animation layer. **Clean Loop Range** is available as a device property action. Select an unlocked layer. Each edit supports native Undo and Redo. **Restore Raw** restores the original keys from the most recent cleanup to its original take and layer.

## Build a release ZIP

Build the host versions you want to distribute, then run the packager from the repository root in PowerShell 7.2 or later. This command packages the three versions offered by the launcher.

```powershell
.\scripts\package_release.ps1 -Version 0.1.0 -MobuVersions 2024,2025,2026 -SmokeTest
```

Omit `-MobuVersions` to package the available builds. Use `-BuildDir` for the gateway/launcher build, `-HudDistDir` for the HUD, and `-Mobu2024PluginDir`, `-Mobu2025PluginDir`, `-Mobu2026PluginDir` or `-Mobu2027PluginDir` for DLLs built elsewhere. Each DLL goes into its own `plugins/mobu<year>/` folder. The extracted folder and ZIP under `dist/` (or `-OutDir`) include a list of the packaged years and SHA-256 checksums. The smoke test previews installation for every included DLL, runs the packaged HUD and gateway stop-event checks, and verifies the ZIP.

## Plugin IPC & Bridge API

Link the CMake target `vcam_ipc`. Its public headers use namespace `vcam`.

| Plugin task | API and lifetime |
|---|---|
| Receive a pose | Call `UdpPoseReceiver::open(port)` and poll `tryReceive()` for an optional `IpcPosePacket`. Each 192-byte little-endian datagram carries a sequence, the phone timestamp, UE row-major and Mobu optical column-major matrices, flags and controls. See [ipc_protocol.hpp](common/include/vcam/ipc_protocol.hpp). |
| Apply camera controls | Keep a `CameraModifierChain` per camera. Set `params`, call `setHold(bool)` for a level or `triggerZeroOut()` once per pulse, then `apply(positionCm, orientation, dtSec)`. Position is in optical matrix elements 12–14. Supply the rotation columns as a unit quaternion in XYZW order. Zeroing removes heading and preserves pitch and roll. The returned pose includes the optical camera-to-world matrix. See [camera_modifiers.hpp](common/include/vcam/camera_modifiers.hpp). |
| Receive commands and report state | Start `TcpJsonClient::start(port, JsonCallbacks{onMessage, onConnectionChanged})`. Dispatch on the JSON `type` using the `ipc::` message structs. Reply to `requestState` with `sendJson(makeIpcJson(ipc::MobuState{…}))`. The gateway replays the most recent phone-requested resolution on reconnect. Callbacks run on the I/O thread. Dispatch SDK work to the plugin's owning thread and call `stop()` there before unloading. |
| Publish DXGI | On the capture thread, call `SharedFrameWriter::open(name)` and `configureDxgi(sharedSlots)` with two or three distinct single-sample, single-mip `DXGI_FORMAT_B8G8R8A8_UNORM` textures created with `D3D11_RESOURCE_MISC_SHARED`. Call `publishDxgi(immediateContext, sourceTexture, timestampHns)` per frame. The writer copies into its retained slots. Configure new slots after resizing. |
| Publish CPU pixels | Call `publishBgra(width, height, strideBytes, pixels, timestampHns)` on the open writer. It creates or resizes a two-slot mapping automatically and accepts padded input rows. Use this path for incompatible adapters. The reader reports `FrameStatus::DxgiUnavailable` when sharing fails. |
| Announce a new frame mapping | After a successful publish in a new generation, send `makeIpcJson(ipc::FrameReady{name, writer.generation()})`. The gateway polls its configured control mapping independently. Timestamps are in 100 ns units. See [shared_frame_ipc.hpp](common/include/vcam/shared_frame_ipc.hpp). |
