# Unreal VCam -> MotionBuilder Architecture

## 1. System Overview (Stages 1–4)

The system decouples network streaming, hardware video encoding, and HUD composition into an independent C++20 Windows gateway process (`vcam_gateway`), keeping DCC integrations lightweight and reusable across MotionBuilder (2024 / 2026+) and future DCCs (e.g., Blender):

1. **Stage 1 (Implemented — Standalone C++20 VCam Gateway)**
   - Implements the exact Unreal Engine 5.8.4 `PixelStreamingVCam` / `PixelStreaming` v1 wire protocol compatible with the official iOS Unreal VCam App (both Flutter 2.3+ and legacy Swift 1.3+ clients).
   - Provides UDP multicast LAN discovery (`230.0.0.3:6667`), binary-framed WebSocket signalling, WebRTC H.264 video streaming, and bidirectional DataChannel handshake/control.
   - Generates a 60fps D3D11 animated test pattern encoded through Windows Media Foundation H.264 MFTs with cross-vendor hardware acceleration (`auto`, `nvenc`, `amf`, `qsv`, and Microsoft software fallback).
   - Parses incoming 73-byte `ARKitTransform` packets, multi-touch inputs, and control commands, converting poses from Unreal Engine coordinates into MotionBuilder world space.

2. **Stage 2 (Implemented — MotionBuilder Native Plugin & Viewport Capture)**
   - `plugins/motionbuilder/` contains a native OpenReality `FBDevice` compiled per host SDK, with loopback IPC, camera control and take recording.
   - After rendering, the device captures an offscreen camera or the main OpenGL viewport. WGL/D3D11 interop publishes BGRA frames to DXGI slots without CPU readback. A double-buffered PBO path publishes to the shared-memory ring.
   - Adds `OneEuroFilter` smoothing, axis scaling, hold/clutch, zero-out, kill-roll, focal length/filmback sync, and `FBPlayerControl` transport/recording controls.

3. **Stage 3 (Planned — Unreal VCam-Style Offscreen Web HUD + GPU Compositing)**
   - `hud/`: Transparent offscreen Web HUD (HTML/CSS/Canvas/SVG) replicating Unreal VCam controls (dials, virtual joysticks, safe frames/letterbox, focal presets, transport bar, bookmarks).
   - Routes normalized multi-touch coordinates (`TouchStart`/`Move`/`End`) into the offscreen renderer and composites HUD + DCC viewport on GPU prior to H.264 encoding.

4. **Stage 4 (Planned — Production Hardening)**
   - Reconnect resilience, multi-device control policies, curve cleanup, and packaged launcher.

---

## 2. Wire Protocol Specification (Audited from UE 5.8.4 + Phone Clients)

### 2.1 UDP Discovery Beacon (`230.0.0.3:6667`)
- **Request (App -> Gateway)**: 7 bytes = `"UEVCam"` (`55 45 56 43 61 6d`) + `u8 version`.
- **Response (Gateway -> App source IP:port unicast, little-endian, packed)**:
  - `[0]`: `u8(0)` server protocol version (no magic prefix)
  - `[1..16]`: `4 x u32le` (`FGuid.A, B, C, D`)
  - `[17..20]`: `u32le` WebSocket port
  - `[21]`: `u8` readiness (`1` = ready, `0` = unavailable)
  - `[22..25]`: `i32le` `strlen + 1` (pure non-empty ASCII friendly name required by Flutter client)
  - `[26..]`: ASCII bytes + `0x00`

### 2.2 WebSocket Signalling
- Server-to-phone JSON messages are sent as **WebSocket binary frames (`opcode 0x2`)** with UTF-8 bytes (no length prefix, no NUL). Inbound text or binary frames are accepted.
- Flow: `open` -> server sends `config` (`{"type":"config","peerConnectionOptions":{"iceServers":[]}}`) -> phone sends `listStreamers` -> server replies `streamerList` -> phone sends `subscribe` -> gateway creates WebRTC offer + in-band DataChannel (`"datachannel"`, ordered, reliable) -> `answer` & `iceCandidate` exchange (`ping` -> `pong`).
- Inbound ICE candidates accept both `sdpMLineIndex` and `sdpMlineIndex` (Flutter casing quirk); outbound candidates emit `sdpMLineIndex`.
- **Critical startup sequence**: Flutter VCam waits up to 5s each for DataChannel open, video track, and a decoded non-zero video frame before starting ARKit. The gateway starts encoding/sending H.264 video with SPS/PPS+IDR immediately upon link readiness without waiting for AR input.

### 2.3 DataChannel Binary Protocol
- **Handshake on open**:
  1. `0xFF` + raw UTF-16LE `Protocol` (`Direction: 0` `ToStreamer`)
  2. `0xFF` + raw UTF-16LE `Protocol` (`Direction: 1` `FromStreamer`)
  3. `0x07` + raw UTF-16LE `InitialSettings` JSON
  4. `0x0C 0x01` (`InputControlOwnership = true`)
  5. `0x00` + `0x01|0x00` (`QualityControlOwnership`: granted only to the first active player to avoid two-phone ping-pong)
- **String encoding asymmetry**:
  - Outbound (`FromStreamer` IDs `1`, `2`, `6`, `7`, `255`): `[1B id][raw UTF-16LE]` (no length prefix, no BOM, no NUL).
  - Inbound `Command` (ID `51` / `0x33`): skip byte 0 (`0x33`) and unconditionally skip bytes `[1..2]` (`Mid(1)` behavior), then decode the remaining even-length bytes as UTF-16LE JSON. Supports both nested lowercase (`{"resolution":{"width":W,"height":H}}`) and dotted keys (`Resolution.Width`, `VCamRequestTransformControl.Force`).
  - Inbound `VCamStringPromptResponse` (ID `101` / `0x65`): `i16le requestId`, `u8 cancelled`, `u16le byteCount`, followed by `byteCount` raw UTF-16LE bytes.
- **`ARKitTransform` (ID `100` / `0x64`, 73 bytes)**:
  - `[0]`: `0x64`
  - `[1..64]`: 16 x `f32le` row-major UE `FMatrix` (`M[0]=Forward`, `M[1]=Right`, `M[2]=Up`, `M[3]=Translation cm` at byte offsets `49, 53, 57`)
  - `[65..72]`: `f64le` timestamp in seconds.
- **1 Hz `Response` (ID `1` / `0x01`)**:
  - Gateway replies every second with `0x01` + raw UTF-16LE decimal count of received ID `100` events, incremented before ownership checks.

### 2.4 Coordinate Conversion (UE -> MotionBuilder)
- UE space: left-handed, `+X` forward, `+Y` right, `+Z` up, centimeters.
- MotionBuilder stage alignment (`B(x, y, z) = (y, z, -x)`): right-handed, `+Y` up, centimeters, UE forward -> `-Z`, UE right -> `+X`, UE up -> `+Y`.
- Optical camera-to-world matrix (`-Z` view forward): column-major `[R, U, -F, P]`.
- Unconstrained FBX camera node matrix (`+X` forward): column-major `[F, U, R, P]`.

---

## 3. MotionBuilder 2024 & 2026 Compatibility Plan
- Local development uses **MotionBuilder 2026.1** (Python 3.11.9, Qt 6.5.3 / PySide6, OpenReality SDK 2026.1.0).
- Target production also includes **MotionBuilder 2024** (Python 3.10.8, Qt 5.15.2 / PySide2).
- The MotionBuilder C++ device plugin builds against the SDK selected with `MOBU_SDK_DIR`. It uses SDK-native layout controls. The gateway, IPC and GL capture library have no dependency on MotionBuilder, Python or Qt.
