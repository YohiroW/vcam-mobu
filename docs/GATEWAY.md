# Gateway and plug-in reference

## Run the gateway

From a source build, run this command at the repository root. In an extracted release, the executable is beside the launcher.

```powershell
.\build\gateway\vcam_gateway.exe --port 8080 --name MobuVCam --encoder auto
```

## Command-line options

| Flag | Default | Description |
|---|---|---|
| `--port <port>` | `8080` | WebSocket signalling port |
| `--name <ascii>` | `MobuVCam` | Pure-ASCII discovery beacon friendly name |
| `--streamer <ascii>` | `MobuVCam` | WebRTC streamer ID shown to client |
| `--encoder <mode>` | `auto` | `auto`, `nvenc`, `amf`, `qsv`, `sw` |
| `--source <source>` | `auto` | `auto` switches between live frames and pattern, `mobu` waits for live frames, `pattern` always generates a pattern |
| `--no-hud` | HUD enabled | Streams video without the overlay. |
| `--hud-scale <scale>` | Saved preference or `1.00` | Sets the starting HUD scale for this run, from `0.75` to `1.50`. Subsequent adjustments in the HUD update the saved preference. |
| `--hud-lang <lang>` | Saved preference or `auto` | Sets the HUD language to `auto` (follow Windows UI language), `en`, or `zh-CN`. |
| `--hud-dir <path>` | Auto-detect | Directory containing the built HUD's `index.html` and assets. The gateway checks beside the executable and in the project layout. |
| `--hud-url <url>` | `vcam://hud/index.html` | Overrides the CEF entry URL, for example with a local Vite dev server. |
| `--control-policy <policy>` | `queue` | `queue` promotes waiting operators and permits forced takeover. `lock` queues requests until the operator releases control or disconnects. `first-only` grants the first available claim and keeps no waitlist. |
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

## Firewall and LAN discovery

The gateway answers multicast discovery on `230.0.0.3:6667`. Use a fixed signalling port for the firewall rule. Preview the rules with `-DryRun`, then run the second command in an elevated PowerShell window.

```powershell
.\scripts\configure_firewall.ps1 -WsPort 8080 -DryRun
.\scripts\configure_firewall.ps1 -WsPort 8080
```

The script allows discovery UDP, signalling TCP and WebRTC UDP for the gateway executable. Reapply the rules after moving the gateway or changing its port. Use `-Remove` to uninstall them. In `auto` source mode, the gateway shows a test pattern when no producer is publishing or the last frame is older than 1.5 seconds.

## Launcher logs and settings

Minimize the launcher to keep the gateway running in the notification area. Double-click the tray icon to restore the window. **Stop Gateway** and **Exit** request a clean shutdown. When auto-restart is enabled, the launcher retries an unexpected exit after 1, 2, then 5 seconds.

**Open Log Folder** opens `%LOCALAPPDATA%\UnrealVCam\logs`, which contains `gateway.log`. The launcher stores settings in `%LOCALAPPDATA%\UnrealVCam\launcher_config.json`.

## Plug-in IPC and bridge API

Link the CMake target `vcam_ipc`. Its public headers use namespace `vcam`.

| Plugin task | API and lifetime |
|---|---|
| Receive a pose | Call `UdpPoseReceiver::open(port)` and poll `tryReceive()` for an optional `IpcPosePacket`. Each 192-byte little-endian datagram carries a sequence, the phone timestamp, UE row-major and Mobu optical column-major matrices, flags and controls. See [ipc_protocol.hpp](../common/include/vcam/ipc_protocol.hpp). |
| Apply camera controls | Keep a `CameraModifierChain` per camera. Set `params`, call `setHold(bool)` for a level or `triggerZeroOut()` once per pulse, then `apply(positionCm, orientation, dtSec)`. Position is in optical matrix elements 12–14. Supply the rotation columns as a unit quaternion in XYZW order. Zeroing removes heading and preserves pitch and roll. The returned pose includes the optical camera-to-world matrix. See [camera_modifiers.hpp](../common/include/vcam/camera_modifiers.hpp). |
| Receive commands and report state | Start `TcpJsonClient::start(port, JsonCallbacks{onMessage, onConnectionChanged})`. Dispatch on the JSON `type` using the `ipc::` message structs. Reply to `requestState` with `sendJson(makeIpcJson(ipc::MobuState{…}))`. The gateway replays the most recent phone-requested resolution on reconnect. Callbacks run on the I/O thread. Dispatch SDK work to the plugin's owning thread and call `stop()` there before unloading. |
| Publish DXGI | On the capture thread, call `SharedFrameWriter::open(name)` and `configureDxgi(sharedSlots)` with two or three distinct single-sample, single-mip `DXGI_FORMAT_B8G8R8A8_UNORM` textures created with `D3D11_RESOURCE_MISC_SHARED`. Call `publishDxgi(immediateContext, sourceTexture, timestampHns)` per frame. The writer copies into its retained slots. Configure new slots after resizing. |
| Publish CPU pixels | Call `publishBgra(width, height, strideBytes, pixels, timestampHns)` on the open writer. It creates or resizes a two-slot mapping automatically and accepts padded input rows. Use this path for incompatible adapters. The reader reports `FrameStatus::DxgiUnavailable` when sharing fails. |
| Announce a new frame mapping | After a successful publish in a new generation, send `makeIpcJson(ipc::FrameReady{name, writer.generation()})`. The gateway polls its configured control mapping independently. Timestamps are in 100 ns units. See [shared_frame_ipc.hpp](../common/include/vcam/shared_frame_ipc.hpp). |

The wire protocol and the commands exchanged with the HUD are documented separately. [Architecture and wire protocol](ARCHITECTURE.md) · [HUD bridge schema](../hud/docs/HUD_BRIDGE_SCHEMA.md)
