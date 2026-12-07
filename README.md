# Unreal VCam for MotionBuilder

**English** · [简体中文](README.zh-CN.md)

Use your phone or tablet as a virtual camera for Autodesk MotionBuilder. The Windows gateway streams the camera view back to your device, so you can frame a shot, pull focus and record camera animation directly into a MotionBuilder take.

![VCam viewfinder framing a 3D model, with focal length and focus dials, joysticks and a record button](image/dcc_view.jpg)

## Build

If you cloned the repository, run `.\build.cmd -MobuVersion 2026` from the repository root, substituting your MotionBuilder year. The build guide also shows how to create the Windows ZIP used in the installation steps. [Build prerequisites, tests and packaging](docs/BUILD.md)

## How to use

You’ll need Windows x64 with MotionBuilder 2024, 2025 or 2026 and the Microsoft Visual C++ x64 runtime. Connect the PC and mobile device to the same LAN subnet. Install Epic’s **Unreal VCam** app on the device. [App Store](https://apps.apple.com/us/app/unreal-vcam/id1547309663) · [Google Play](https://play.google.com/store/apps/details?id=com.epicgames.live_link_vcam)

1. **Install the plug-in.** Close MotionBuilder. Extract the entire `UnrealVCam-Mobu-<version>-win64.zip` to a permanent folder and open `vcam_launcher.exe`. Under **Setup & MotionBuilder**, select your MotionBuilder year and click **Install MoBu Plug-in**. For **UserEnv (No Admin)**, sign out of Windows and back in after installation. Choose **System** for side-by-side versions.
2. **Start the gateway.** Keep the default **WS Port** (`8080`) or choose another fixed port. Click **Configure Firewall**, approve the Windows prompt, then click **Start Gateway**.
3. **Set up the camera.** Open your scene. Drag **Unreal VCam** from **Asset Browser → Templates → Devices** into it. In the device panel, click **Create VCam Camera** or select an existing **Target Camera**. Enable **Online** and **Live**. Under **Navigator → System**, check **Always Refresh Viewer**.
4. **Connect and frame the shot.** Open Unreal VCam and select the gateway (default name `MobuVCam`), or enter the LAN `IP:Port` shown in the launcher. Move the device. The bound camera should follow, and its view should update on your screen.
5. **Record a take.** Tap **REC**, perform the move, then tap the same button to stop. Turn off **Live** in MotionBuilder and scrub the current take to review the recorded camera animation.

## Troubleshooting

**The feed freezes when you switch away from MotionBuilder.** In **Navigator → System**, enable **Always Refresh Viewer**. The plug-in captures frames after the Viewer renders, so an idle Viewer interrupts the live feed. Click **Save User Settings** in the Profiling Center to keep this setting for future sessions. [Autodesk’s Profiling Center reference](https://help.autodesk.com/cloudhelp/2025/ENU/MotionBuilder-Reference/files/MotionBuilder-Windows/GUID-49241A0A-F330-49B1-A041-1113A478F5BB.html)

**The app shows a test pattern.** The phone is receiving video from the gateway. Check that **Video Source** is set to `auto` or `mobu`, then verify that the device is **Online** and **Live** with a **Target Camera** selected.

## Reference

- [Camera controls, recording and curve cleanup](docs/CAMERA.md)
- [Gateway options, networking, logs and plug-in API](docs/GATEWAY.md)
- [Architecture and wire protocol](docs/ARCHITECTURE.md)
