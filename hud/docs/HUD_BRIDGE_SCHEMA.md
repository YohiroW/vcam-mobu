# VCam offscreen HUD bridge · v1

The entry point is `vcam://hud/index.html`. Serve the contents of `hud/dist/` from the scheme with the correct HTML, JavaScript module and CSS MIME types. All bundle references are relative. The native surface has a transparent background. Its controls paint their own translucent fills over the video compositor. Logical coordinates throughout this contract are CSS pixels.

## Loading and delivery

1. The host installs `window.__VCAM_NATIVE__.postMessage(rawJson: string)` before the entry module runs. One call carries one UTF-8-compatible JSON object. The adapter should deliver commands in call order on the owning host thread.
2. The HUD installs `window.vcamHud.onHostMessage(msg)` and `window.vcamHud.onHostMessageJson(rawJson)` before sending `{"type":"hudReady","version":1}`. Either endpoint accepts host updates. The JSON entry point parses a string and validates it before dispatch.
3. In response to readiness, the host sends a complete `stateSnapshot` and the current `viewportMetrics`. A reload starts a new session. Send a new snapshot on reconnect or `requestState` and send new metrics when the logical surface or safe area changes.
4. Send ordered `statePatch` messages for subsequent edits. A snapshot replaces the state. A patch merges supplied fields within each top-level section, replaces whole arrays/tuples, and preserves omitted fields. An empty array clears a collection. Explicit `null` clears bookmark selection. The host publishes the effective camera and transport state after handling commands.
5. Unrecognized types, versions, keys, malformed JSON, invalid field types, non-finite numbers and invalid tuple lengths are discarded as a whole. Outbound commands pass the same runtime validation before serialization. `protocol.ts` defines both guards and the inferred TypeScript types.

For CEF `ExecuteJavaScript`, serialize the message once to JSON and serialize that entire string as a JavaScript string literal. Pass the escaped literal to `window.vcamHud.onHostMessageJson(...)`. This preserves quotes, backslashes, line breaks and Unicode in names and prompt results.

```js
// Equivalent source construction for a host with a JSON serializer.
const raw = JSON.stringify({
  type: 'statePatch', version: 1, patch: { camera: { focusDistanceCm: 250 } }
})
const script = 'window.vcamHud.onHostMessageJson(' + JSON.stringify(raw) + ')'
```

## Host → HUD

| Type | Required fields | Optional fields and behavior |
| --- | --- | --- |
| `stateSnapshot` | `version: 1`, `state: HudState` | Replaces the complete state, including collections. |
| `statePatch` | `version: 1`, `patch: HudStatePatch` | Any subset of the state fields below. Supplied collection entries must be complete. |
| `stringPromptResult` | `requestId` signed 16-bit integer, `cancelled` boolean, `text` string | Completes the matching pending prompt once. Unmatched, duplicate, cancelled and whitespace-only results cause no edit. |
| `viewportMetrics` | `width`, `height` positive logical dimensions, `safeArea` object with nonnegative `top`, `right`, `bottom`, `left` logical insets | `deviceHint` is `phone`, `tablet` or `desktop`. Send usable insets for this orientation. Controls lie inside the insets and the video guides cover the whole surface. |

## State fields

All names are case-sensitive. Numeric fields use finite JSON numbers. Frame indices and counts are JavaScript safe integers. Strings hold display text unless an enum is specified. State objects and arrays are required in a snapshot, apart from fields explicitly marked optional.

| Section | Fields | Units and meaning |
| --- | --- | --- |
| `connection` | `dccConnected`, `trackingActive`, `hasControl` | Booleans for an attached DCC, active tracking and transform ownership. LIVE requires all three and a released clutch. |
| | `streamFps`, `poseHz` | Nonnegative delivered video frames/s and tracked poses/s. Zero means idle or unavailable. |
| | `cameraName`, `captureTransport` | Strings for the active DCC camera and the host's capture transport. |
| | `captureWidth`, `captureHeight` | Nonnegative integer capture dimensions in physical pixels. Zero is available for idle capture. |
| | `clientCount`, `viewerCount`, `queuedCount` | Optional nonnegative integers. Viewers include every connected client without transform control. Queued clients are a subset of viewers. |
| | `controlPolicy` | Optional `queue`, `lock` or `first-only`. The status bar shows operator and viewer counts for multiple clients, or the restricted policy for a single client. Older hosts may omit the session fields. |
| `camera` | `focalLengthMm`, `filmWidthMm`, `filmHeightMm` | Positive millimetres. The focal control spans 10–300 mm. The sensor fields are the horizontal and vertical filmback dimensions. |
| | `filmbackName`, `fovDeg` | Display name and horizontal field of view in degrees, 0–180. The mock computes `2 × atan(filmWidthMm / (2 × focalLengthMm))` in degrees. |
| | `focusDistanceCm` | Positive centimetres in MotionBuilder scene space. The editable range is 20–5000 cm. Display is cm below 1 m and metres above. A host far-focus value of at least 100,000,000 cm displays INF. |
| | `aperture` | Positive f-number. The iris control spans f/1.4–f/22. |
| `pose` | `panDeg`, `tiltDeg`, `rollDeg` | Signed angles in degrees. |
| | `positionCm` | Exactly three signed scene positions [x, y, z], in centimetres. |
| `modifiers` | `axisScale` | [x, y, z] motion multipliers, each 0.1–10.0. Unity is 1. |
| | `posCutoff`, `rotCutoff` | Nonnegative minimum cutoff frequency in Hz for position and orientation. Zero selects raw pass-through. Positive lower frequencies increase smoothing. |
| | `killRoll`, `hold`, `holdLocked` | Booleans for suppressed roll, active clutch and the HUD's latched clutch indicator. |
| `joysticks` | `visible`, `flightMode` | Visibility boolean and `planar` or `localFlight`. |
| | `moveSpeed`, `lookSpeed` | Independent unitless speed multipliers, each 0.1–5.0. |
| | `invertPan`, `invertTilt` | Input inversion booleans. Inversion applies to the associated look axis; the standard right-stick vertical gesture drives crane. |
| `transport` | `isPlaying`, `isRecording`, `isLooping` | Playback, tally and loop booleans. |
| | `currentFrame`, `startFrame`, `stopFrame` | Signed integer timeline frame numbers. Start and stop are inclusive. Supply an ordered span. |
| | `fps`, `timecode`, `takeName` | Nonnegative project frame rate (frames/s), host-formatted SMPTE timecode string and active take name. The host supplies its own rate and drop-frame formatting. |
| `takes` | Array of `{name, startFrame, stopFrame}` | Name string identifies a take. Both inclusive endpoints are signed integer frame numbers. |
| `bookmarks` | Array of `{id, index, name, focalLengthMm?}` | Stable string ID, nonnegative integer display index, display name and optional positive lens focal length in mm. |
| `activeBookmarkId?` | String or `null` | ID of the selected bookmark. May be omitted. |
| `viewfinder` | `matteAspect` | `off`, `16:9`, `1.85:1`, `2.39:1`, `4:3` or `9:16`. Matte fits a centred rectangle of the exact selected aspect. |
| | `matteOpacity` | Black matte alpha 0–1. Quick choices are 0, 0.5, 0.75 and 1. |
| | `guide` | `off`, `thirds`, `safe`, `golden` or `crosshair`. Safe rectangles are 90% and 80% of the active image in each dimension. |
| | `reticle`, `tallyBorder` | `off`, `cross`, `dot` or `brackets` at frame centre and a boolean enabling recording tally corners. |
| | `uiScale` | Control size multiplier in [0.75, 1.50], default 1.00. The logical viewport, viewfinder geometry and device scale are independent of this value. |
| | `language`, `resolvedLanguage` | Optional language preference (`auto`, `en`, `zh-CN`; default `auto`) and host-resolved active locale (`en` or `zh-CN`). |

## HUD → host

| Type | Payload and behavior |
| --- | --- |
| `hudReady` | `version: 1`. The inbound endpoints are ready for the first snapshot and metrics. |
| `requestState` | No additional fields. Return a complete snapshot. |
| `setUiScale` | Required finite `scale` in [0.75, 1.50]. The gateway rounds to two decimals, patches `viewfinder.uiScale` and persists it locally. The HUD stepper moves by 0.05. Presets are 0.85, 1.0, 1.2, 1.35 and 1.5. |
| `setLanguage` | Required `language` in `auto`, `en` or `zh-CN`. The gateway resolves `auto` against the Windows UI language, patches `viewfinder.language` and `viewfinder.resolvedLanguage`, and persists the preference locally. |
| `setCameraParams` | Any subset of positive `focalLengthMm`, `filmWidthMm`, `filmHeightMm`, `focusDistanceCm`, `aperture` in the units above. Filmback presets send both dimensions together. |
| `setModifiers` | Any subset of `axisScale`, `posCutoff`, `rotCutoff`, `killRoll`, `hold` as above, plus optional boolean `zeroOut`. Each `zeroOut: true` triggers one recenter operation. Consume the pulse once. |
| `joystickInput` | Required `move: [strafeX, craneY, dollyZ]`, `look: [panYaw, tiltPitch]`, `flightMode`, `moveSpeed`, `lookSpeed`. Every vector component is normalized to [−1, 1]. Use the same mode and multiplier ranges as the joystick state. Positive axes mean right, up, forward, pan right and tilt up, respectively, before inversion. |
| `transport` | Required `action` in `play`, `pause`, `stop`, `record`, `goto_start`, `goto_end`, `goto_frame`, `step_back`, `step_forward`, `toggle_loop`. `frame` is a signed integer required for `goto_frame` and optional for other actions. Optional `overrideTake` string names the recording destination; empty or omitted uses the current take. |
| `takeAction` | Required `action: "select"` or `"create"` and `name` string. The mock selects the requested take, creating it once on a create action. |
| `bookmarkAction` | `action: "save"` accepts optional `name`. `"recall"` and `"delete"` require a string `id`. `"step"` requires integer `delta` equal to −1 or +1. The mock steps in list order with wraparound and recalls pose and lens. |
| `requestStringPrompt` | Required `requestId` signed 16-bit integer, `title` string and `defaultValue` string. The HUD allocates a free nonnegative ID in 0–32767 for each pending request. Pair with one `stringPromptResult` using the same ID. |
| `setHudVisibility` | Required `hidden` boolean. The HUD hides its controls immediately, preserves the viewfinder overlays and leaves an eye control for reveal. The host should continue delivering input and state. |

### Input and control lifecycle

- Each stick and dial owns one native `touch.identifier`. The two sticks compose independent axes. The left stick supplies strafe and dolly, the right supplies crane and pan. The standard mapping sends zero tilt. An inversion preference for future tilt input is carried in state.
- A radial deadzone of 0.08 precedes circular clamping and remapping of the remaining travel to 0–1. Active sticks emit at animation-frame cadence. Release or cancellation synchronously sends neutral values for the released stick while preserving the other stick's contribution. Blur, page hide, document hiding and unmount flush active sticks. The on-screen knob springs back independently of the command.
- Both dial rings support identified touch and desktop mouse drag. The ring where the gesture starts owns it through release. The outer ring snaps to labelled discrete stops. The inner wheel accumulates vertical travel from its starting value, quantizes to the bound control's step and clamps to its editable range. The active ring lights cyan and an inward-facing badge shows `FINE` or `PRESET` alongside the formatted value.
- HOLD sends `hold: true` immediately on press. A release before 260 ms toggles the latched state. A longer press releases the clutch on lift. An interrupted gesture restores its previous latch. `holdLocked` describes UI intent; the native modifier is the single effective `hold` boolean.
- Scale stabilization uses `Hz = 10 × 0.03^((p−1)/99)` for `1 ≤ p ≤ 100`. Its inverse is `p = 1 + 99 × log(Hz/10)/log(0.03)`. Zero maps to zero in both directions. Positive inputs outside the curve clamp to the nearest endpoint. A 1% setting is 10 Hz, and 100% is 0.3 Hz. Send the full-precision cutoff; round only the displayed value.
- Viewfinder guides, joystick presentation, inversion, dial binding and clutch latch can be edited locally. Speed and flight mode travel on each stick command. A later host patch for a state field supersedes its local value. Binding, open panels and visible/hidden chrome are session UI state.
- The browser preview restores UI scale from the `vcam.hud.uiScale` localStorage key and language preference from `vcam.hud.language` (or `?lang=auto|en|zh-CN`). Resetting the mock clears both keys. The native gateway restores UI scale and language from its preference file or the `--hud-scale` / `--hud-lang` startup overrides.

### Stage 3B adapter mapping

`vcam::ipc::SetCameraParams` and `SetModifiers` use full C++ JSON structures. Keep the last authoritative values, merge the sparse HUD fields, and build complete IPC messages. Map `focusDistanceCm` directly to `focusDistance` in cm. Keep sensor dimensions in mm; the MotionBuilder plugin applies its own mm-to-inch conversion. Keep the last valid positive camera values when the DCC reports an unavailable camera. `posCutoff` and `rotCutoff` map directly to the One Euro minimum cutoff frequencies in Hz; native values at or below zero select pass-through, represented as zero on the HUD wire.

Map normalized vectors directly to `IpcPosePacket.joystickMove[3]` and `joystickLook[2]`. The adapter owns the flight mode and speed interpretation. Map `requestStringPrompt` to `buildStringPromptCommand(requestId, title, defaultValue)` and forward `StringPromptResponse { requestId, cancelled, text }` as `stringPromptResult`.

The current MotionBuilder handler implements focal length, filmback, focus, motion modifiers and a subset of transport. The v1 HUD also exposes iris, timeline stepping/looping, bookmarks, take management and HUD preferences. The mock implements those operations for preview. Native mappings and D3D11/CEF composition belong to Stage 3B.

## Standalone preview

From `hud/`, run `pnpm install` and `pnpm dev`. The HUD selects the mock automatically when the native transport is absent. `?mock=1` forces it and `?mockBar=0` hides the toolbar. The mock passes incoming messages through the same installed `window.vcamHud` endpoint as a native host.

Open **MOCK** to select the full window, Tablet 4:3 (1024 × 768), Tablet Wide (1194 × 834), Monitor 16:9 (1280 × 720) or Phone Wide (869 × 425). Presets use zero host insets and scale the logical surface to fit the window. An outline marks the native Settings gear position. Choose the studio, checkerboard, dark or bright backdrop, toggle DCC connection or handheld sway, inspect the last 32 outbound JSON messages, or reset the studio. Bookmark and take prompts support Enter, Escape, confirm and cancel.

`pnpm typecheck`, `pnpm test` and `pnpm build` verify the TypeScript project, Vitest suite and offline bundle. `pnpm preview` serves the built bundle for ordinary browser testing. The native scheme serves the same assets directly.
