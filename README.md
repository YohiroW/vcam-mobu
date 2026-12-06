# unreal_vcam_mobu

Standalone C++20 Virtual Camera Gateway enabling the official iOS/Android **Unreal VCam** app to connect directly to non-Unreal DCCs, starting with **Autodesk MotionBuilder** (targeting 2024 & 2026).

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the full architecture and audited wire protocol reference.

## Project Structure

- `gateway/` — Standalone C++20 VCam Gateway (`vcam_core` library + `vcam_gateway.exe`)
  - UDP Multicast Discovery (`230.0.0.3:6667`)
  - WebSocket Signalling & WebRTC (`libdatachannel` + `MbedTLS`)
  - DataChannel Protocol & Session State (`ARKitTransform`, `Touch*`, `Command`, `VCamStringPromptResponse`)
  - D3D11 Animated Test Pattern & Cross-Vendor Media Foundation H.264 MFT Encoder (`nvenc`, `amf`, `qsv`, `sw`)
- `common/` — `vcam_ipc` static library for loopback IPC, D3D11 frame sharing, pose filters and camera modifiers
- `tests/` — Wire protocol, IPC, camera modifiers, WGL frame transport, responsive HUD layout, high-DPI touch and H.264 compositing/encoding tests
- `plugins/motionbuilder/` — Native OpenReality device and SDK-independent OpenGL frame bridge
- `cmake/` — CMake modules (`FindMbedTLS.cmake`) and MbedTLS user config bridging `FetchContent` dependencies
- `scripts/` — MotionBuilder plugin deployment helper (`install_mobu_plugin.ps1`)
- `hud/` — Vite, TypeScript and Preact Web HUD. CEF loads the built bundle offline at `vcam://hud/index.html`. The browser preview runs a mock host implementing the same [JSON Bridge v1](hud/docs/HUD_BRIDGE_SCHEMA.md).

## Build (Windows x64 + VS 2026 / MSVC + Ninja)

Build the HUD bundle first using the commands below. From a Visual Studio x64 developer prompt, configure and build the gateway and run CTest.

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

## Web HUD Preview & Build

Run these from the repository root. The dev server prints its preview address. Open **MOCK** to try the 4:3 tablet, wide tablet, 16:9 monitor or ultra-wide phone presets. The tablet layout covers aspect ratios through 1.65, including 16:10. The outline gear shows where Unreal VCam places its native Settings button. Stop the dev server with Ctrl+C before continuing in the same shell.

```sh
pnpm --dir hud install
pnpm --dir hud dev
pnpm --dir hud build
pnpm --dir hud test
```

The gateway and the CEF tests load `hud/dist/` directly. Rebuild the bundle after editing the HUD.

Open **VIEWFINDER → UI scale** to resize the controls from 0.75× to 1.50×. Tap **−** or **+** for 0.05× steps, or tap a preset. The initial scale is 1.00×. The gateway saves each adjustment to `%LOCALAPPDATA%\UnrealVCam\hud_prefs.json`. Browser previews also offer the control under **MOCK** and remember it in browser storage. **MOCK → Reset** restores 1.00×.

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
| `--hud-dir <path>` | Auto-detect | Directory containing the built HUD's `index.html` and assets. The gateway checks beside the executable and in the project layout. |
| `--hud-url <url>` | `vcam://hud/index.html` | Overrides the CEF entry URL, for example with a local Vite dev server. |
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
2. **Windows Firewall**: If your active LAN adapter is on a `Public` network profile, allow inbound UDP `6667`, TCP `8080`, and WebRTC UDP traffic for `vcam_gateway.exe` (run in an elevated PowerShell):
   ```powershell
   New-NetFirewallRule -DisplayName "Unreal VCam Gateway" -Direction Inbound -Program (Resolve-Path .\build\gateway\vcam_gateway.exe).Path -Action Allow -Profile Any
   ```
3. Launch `vcam_gateway.exe` and open **Unreal VCam** on iPhone/iPad:
   - `MobuVCam` should appear automatically via LAN discovery, or connect manually to `<PC_LAN_IP>:8080`.
   - In `auto` mode you should see the live DCC viewport when a producer is publishing. The gateway streams an animated test pattern when the producer is absent or its last frame is older than 1.5 seconds.

## Build and install the MotionBuilder device

Build one DLL per MotionBuilder release. From a Windows command prompt in the repository root, use the x64 release CRT and the SDK belonging to the host you will launch (adjust the Visual Studio and SDK paths below if installed elsewhere).

```bat
call "<VS_INSTALL_DIR>\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DVCAM_BUILD_MOBU_PLUGIN=ON "-DMOBU_SDK_DIR=C:/Program Files/Autodesk/MotionBuilder 2026/OpenRealitySDK"
cmake --build build
ctest --test-dir build --output-on-failure
```

For 2024, configure a separate build against your installed 2024 SDK. Substitute its actual path.

```bat
cmake -S . -B build-2024 -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DVCAM_BUILD_MOBU_PLUGIN=ON "-DMOBU_SDK_DIR=C:/Program Files/Autodesk/MotionBuilder 2024/OpenRealitySDK"
cmake --build build-2024 --target or_vcam_mobu
```

The output is `build\plugins\motionbuilder\or_vcam_mobu.dll`. The IPC and GL libraries are linked statically. The destination machine needs the Microsoft x64 Visual C++ runtime for the build toolchain. With `VCAM_BUILD_MOBU_PLUGIN=OFF` (the default), the gateway and GL tests build independently of the Autodesk SDK.

Close MotionBuilder before deployment. The installer defaults to the 2026 installation's `bin\x64\plugins` folder. Preview the destination, then install the DLL. Use `-MobuDir` and `-BuildDir` to select a different release.

```powershell
.\scripts\install_mobu_plugin.ps1 -WhatIf
.\scripts\install_mobu_plugin.ps1 -BuildDir .\build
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
| Lens and filmback | Drag the left curved dial for focal length and the right dial for focus distance. The outer ring selects presets and the inner ring makes fine adjustments. Tap a top readout to open its settings. **IRIS** reads and writes the bound camera's custom **VCam Aperture** f-stop property. Filmback travels over IPC in millimetres and converts to inches in the SDK. |
| Joysticks | Both sticks start visible. Tap **STICKS** on the bottom bar to hide or restore them. Drag the left stick to strafe and dolly, and the right stick to crane and pan. In **JOYSTICKS**, choose **LOCAL FLIGHT** to translate along the camera's orientation or **PLANAR** to travel relative to its heading. |
| Tracking | Press and hold **HOLD** to clutch, then release to resume. A quick tap locks the clutch and a second tap unlocks it. **ZERO** recenters position and heading. **KILL ROLL** levels the camera. **SCALE** adjusts translation per axis and stabilization. |
| Timeline and recording | Expand **TIMELINE** to scrub, step frames, jump to the ends, play, pause or toggle looping. Arm device recording in MotionBuilder and tap **REC** to record into the active take. Stop recording, disable **Live**, and scrub the take to inspect the camera curves. |
| Takes and bookmarks | Open **TAKES** to switch takes or create one. New take and bookmark names use the iPhone's native `StringPrompt`. In **BOOKMARKS**, save or recall a camera pose and lens settings, or step between bookmarks using the **BM** arrows. Saving the scene persists the bookmarks and current selection in the `.fbx`. |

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
