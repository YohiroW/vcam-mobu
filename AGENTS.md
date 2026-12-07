# Repository Guidelines

## Project structure

- `gateway/` contains the C++20 WebRTC server, video encoder, and HUD compositor. `plugins/motionbuilder/` contains the OpenReality device that drives the camera and captures the viewport. Their shared IPC and camera math live in `common/`.
- `hud/src/` contains the Preact/TypeScript overlay, its native bridge, and a mock host for browser development. When changing bridge messages, update both implementations and the [HUD bridge schema](hud/docs/HUD_BRIDGE_SCHEMA.md).
- `launcher/` contains the Windows launcher and its `res/` assets. `scripts/` handles builds, installation, and release packaging. `image/` holds README imagery.

## Build and run

Run these commands from the repository root on Windows x64. For toolchain prerequisites and SDK discovery, see the [Windows build guide](docs/BUILD.md).

- `.\build.cmd -MobuVersion 2026 -Test` builds the HUD, gateway, launcher, and plug-in, then runs Vitest and CTest. Select the year matching your OpenReality SDK.
- `.\build.cmd -GatewayOnly -Test` builds and tests without the Autodesk SDK. To stream a test pattern from that build, run `.\build-gateway\gateway\vcam_gateway.exe --source pattern`.
- `pnpm --dir hud install --frozen-lockfile` installs HUD dependencies. Run `pnpm --dir hud dev` for the browser preview. Run `pnpm --dir hud build` after edits because the gateway and CEF tests load `hud/dist/`.

## Coding style

Use two-space indentation in C++ and TypeScript and four spaces in Python. Follow the surrounding file for other formatting since the repository has no configured formatter or linter. In shared C++, follow names such as `camera_modifiers.cpp`, `CameraModifierChain`, and `triggerZeroOut`. Use PascalCase for Preact components and their filenames, such as `TopBar.tsx`. Give each conditional branch its own line and body. Run `pnpm --dir hud typecheck` for TypeScript changes.

## Testing

Cover the changed behavior and add a regression case for bug fixes when feasible. The project sets no minimum coverage percentage.

Add native regressions as `tests/test_<feature>.cpp` and register them in `tests/CMakeLists.txt`. Rerun a focused test with `ctest --test-dir build -R vcam_protocol_tests --output-on-failure`, substituting your build directory and test name. Put HUD tests in `hud/src/__tests__/` as `*.test.ts` or `*.test.tsx` and run `pnpm --dir hud test`. For device changes, run `tests/test_mobu_device.py` with the matching host's `mobupy.exe` and plug-in on its search path.

## Commits and pull requests

Use an imperative commit subject that names the affected behavior, as in `Fix dropdowns in the offscreen HUD`. In a PR, describe the user-visible change, link any related issue, and list the checks and MotionBuilder versions tested. Include a screenshot for visible HUD or launcher changes.
