# Camera controls and recording

For installation and connection, see the [quick start](../README.md#how-to-use).

## Target camera and capture

**Create VCam Camera** creates and binds a free camera. To drive an existing camera, select it under **Target Camera**. If the camera must keep its Interest, clear **Auto Detach Interest** before selecting it. With the default setting, the device detaches the Interest so the phone can drive rotation.

| Capture Mode | What the phone shows |
| --- | --- |
| Auto | The device tries to render the target camera at the requested resolution. If offscreen rendering fails, it captures the main viewport. |
| MainViewport | The active MotionBuilder viewport. Select the target camera in the Viewer to match the framing on the phone. |
| OffscreenCamera | Only the target camera. The device reports a capture failure if MotionBuilder cannot render offscreen. |

The device follows resolution requests from the phone. Use **Capture Size** for a manual override and **Max FPS** to limit capture independently of the timeline frame rate. If the device and gateway cannot share a D3D11 adapter, enable **Force PBO/SHM (CPU Readback)**.

## Viewfinder controls

| Control | How to use it |
| --- | --- |
| Lens | Drag **FOCAL** on the left to change focal length and **FOCUS** on the right to change focus distance. The outer ring selects presets and the inner ring makes fine adjustments. Expand the top-left focal length readout to access the other camera settings. **IRIS** sets the bound camera’s custom **VCam Aperture** property in f-stops. |
| Joysticks | Use the left stick to strafe and dolly, and the right stick to crane and pan. **STICKS** toggles both. In **JOYSTICKS**, select **LOCAL FLIGHT** to follow the camera’s orientation or **PLANAR** to move relative to its heading. |
| Tracking | Press and hold **HOLD** to pause tracking while you reposition the phone. Release to resume. A quick tap locks or unlocks the clutch. **ZERO** recenters position and heading, **KILL ROLL** levels the camera, and **SCALE** adjusts per-axis translation and stabilization. |
| Bookmarks | Open **BOOKMARKS** to save or recall a camera pose and lens settings. The **BM** arrows step between bookmarks. Saving the scene preserves bookmarks and their selection in the FBX file. |
| Display | Tap the eye at the top center to hide or restore the controls. Under **VIEWFINDER**, adjust **UI scale** (0.75× to 1.50×) or switch between English, Simplified Chinese and the Windows system language. |

The gateway saves HUD preferences in `%LOCALAPPDATA%\UnrealVCam\hud_prefs.json`. The browser preview keeps its own settings in browser storage. **MOCK → Reset** restores 1.00× scale and automatic language selection.

## Record and review a take

1. Open **TAKES** to select or create a take. Take and bookmark names can be entered on the phone.
2. Tap **REC** and move the device to record the shot. Tap the same button to stop.
3. Turn off **Live** in MotionBuilder. Scrub the take to review the recorded camera motion and lens curves. On the phone, expand **TIMELINE** to scrub, step frames, play or loop.

## Clean recorded curves

In the device’s **Curve Cleanup** panel, enable **Auto Cleanup** to process the recorded interval when recording stops. **Unwrap Euler** is enabled by default. **Smooth** applies zero-phase smoothing with a default window of 0.06 seconds. **Reduce Keys** simplifies the curves within position and rotation tolerances (defaults of 0.25 cm and 0.15°). Smoothing and key reduction start disabled.

Select an unlocked animation layer. Use **Clean Last Rec** for the most recent recording, **Clean Full Take** for the current take and layer, or the **Clean Loop Range** property action for the loop interval. Each edit supports native Undo and Redo. **Restore Raw** restores the original keys from the most recent cleanup to their original take and layer.
