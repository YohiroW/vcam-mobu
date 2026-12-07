"""Run with mobupy for cleanup and persistence, or in the Python Editor for live binding too."""

import json
import math
import os
import tempfile
import time


CLEANUP_DEFAULTS = {
    "AutoCleanupCurves": True, "CleanupUnwrapEuler": True, "CleanupSmooth": False,
    "CleanupSmoothWindow": 0.06, "CleanupReduceKeys": False,
    "CleanupPosTolerance": 0.25, "CleanupRotTolerance": 0.15,
}


def run():
    import pyfbsdk as fb

    fresh_standalone = not hasattr(fb, "FBSystem")
    if fresh_standalone:
        import pyfbstandalone

        pyfbstandalone.initialize()

    device = fb.FBCreateObject("Browsing/Templates/Devices", "Unreal VCam", "VCam regression")
    assert device is not None, "Add the built plug-in directory to MOTIONBUILDER_PLUGIN_PATH"
    try:
        assert device.Status == "Offline"
        assert device.Information == "UDP 19850 | TCP 19851 | DXGI/PBO"
        assert device.HardwareVersionInfo == "Unreal VCam Bridge v1.0"
        assert device.PropertyList.Find("Auto Detach Interest").Data
        print("PASS: device metadata and Auto Detach Interest default")
        for name, expected in CLEANUP_DEFAULTS.items():
            prop = device.PropertyList.Find(name)
            assert prop is not None and prop.Data == expected, name
        check_lens_animation(fb, device)
        check_curve_cleanup(fb, device)
    except BaseException:
        device.FBDelete()
        raise
    app_state = fb.FBApplication().ApplicationState
    if app_state == fb.FBApplicationState.kFBInteractive:
        run_on_idle(fb, check_binding(fb, device))
    elif fresh_standalone or app_state == fb.FBApplicationState.kFBMobuPy:
        check_bookmark_persistence(fb, device)
        check_lens_fbx_persistence(fb)
    else:
        device.FBDelete()


def check_bookmark_persistence(fb, device):
    scene = fb.FBSystem().Scene
    if device not in scene.Devices:
        scene.Devices.append(device)
    saved = {"bookmarks": [{"id": "bm-4", "index": 4, "name": "Wide"}],
             "activeBookmarkId": "bm-4", "nextBookmarkIndex": 5}
    device.PropertyList.Find("Bookmarks JSON").Data = json.dumps(saved)
    changed = {name: (not value if isinstance(value, bool) else value * 2)
               for name, value in CLEANUP_DEFAULTS.items()}
    for key, value in changed.items():
        device.PropertyList.Find(key).Data = value
    name = device.Name
    app = fb.FBApplication()
    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, "bookmarks.fbx")
        assert app.FileSave(path)
        assert app.FileNew()
        assert app.FileOpen(path)
        loaded = next(d for d in fb.FBSystem().Scene.Devices if d.Name == name)
        assert json.loads(loaded.PropertyList.Find("Bookmarks JSON").Data) == saved
        for key, value in changed.items():
            assert loaded.PropertyList.Find(key).Data == value, key
        loaded.FBDelete()
    print("PASS: bookmark collection and selection survive FBX save/load")
    print("PASS: all seven curve cleanup settings survive FBX save/load")


def _proj_fov_deg(fb, camera):
    matrix = fb.FBMatrix()
    camera.GetCameraMatrix(matrix, fb.FBCameraMatrixType.kFBProjection)
    hfov = 2.0 * math.degrees(math.atan(1.0 / matrix[0]))
    vfov = 2.0 * math.degrees(math.atan(1.0 / matrix[5]))
    return hfov, vfov


def check_lens_animation(fb, device):
    system = fb.FBSystem()
    player = fb.FBPlayerControl()
    original_take, original_time = system.CurrentTake, system.LocalTime
    out_nodes = {node.Name: node for node in device.AnimationNodeOutGet().Nodes}
    for name in ("Translation", "Rotation", "FocalLength", "FocusDistance", "Aperture"):
        assert name in out_nodes, f"Missing output animation node: {name}"

    def at(seconds):
        t = fb.FBTime()
        t.SetSecondDouble(seconds)
        return t

    camera = fb.FBCamera("Lens regression camera")
    take = fb.FBTake("Lens regression take")
    system.Scene.Takes.append(take)
    system.CurrentTake = take
    try:
        camera.FrameSizeMode = fb.FBCameraFrameSizeMode.kFBFrameSizeFixedResolution
        camera.ResolutionMode = fb.FBCameraResolutionMode.kFBResolutionCustom
        camera.ResolutionWidth = 1280
        camera.ResolutionHeight = 720
        camera.FilmBackType = fb.FBCameraFilmBackType.kFBFilmBackCustom
        camera.FilmSizeWidth = 24.0 / 25.4
        camera.FilmSizeHeight = 13.5 / 25.4
        camera.ApertureMode = fb.FBCameraApertureMode.kFBApertureFocalLength
        camera.FocalLength.SetAnimated(True)
        focal_node = camera.FocalLength.GetAnimationNode()
        assert focal_node is not None
        for sec, val in ((0.0, 35.0), (1.0, 35.0), (1.016, 85.0), (2.0, 85.0)):
            focal_node.KeyAdd(at(sec), [val], fb.FBInterpolation.kFBInterpolationLinear)

        camera.FocusDistanceSource = fb.FBCameraFocusDistanceSource.kFBFocusDistanceSpecificDistance
        camera.FocusSpecificDistance.SetAnimated(True)
        focus_node = camera.FocusSpecificDistance.GetAnimationNode()
        assert focus_node is not None
        focus_node.KeyAdd(at(0.0), [100.0], fb.FBInterpolation.kFBInterpolationLinear)
        focus_node.KeyAdd(at(2.0), [500.0], fb.FBInterpolation.kFBInterpolationLinear)

        # Verify legacy non-animatable "VCam Aperture" can be upgraded while preserving its value.
        old_ap = camera.PropertyCreate("VCam Aperture", fb.FBPropertyType.kFBPT_double, "Number", False, True, None)
        old_ap.Data = 4.5
        assert not old_ap.IsAnimatable()
        preserved = old_ap.Data
        camera.PropertyRemove(old_ap)
        ap = camera.PropertyCreate("VCam Aperture", fb.FBPropertyType.kFBPT_double, "Number", True, True, None)
        ap.Data = preserved
        assert ap.IsAnimatable() and abs(ap.Data - 4.5) < 1e-6
        ap.SetAnimated(True)
        ap_node = ap.GetAnimationNode()
        assert ap_node is not None
        ap_node.KeyAdd(at(0.0), [2.8], fb.FBInterpolation.kFBInterpolationLinear)
        ap_node.KeyAdd(at(2.0), [8.0], fb.FBInterpolation.kFBInterpolationLinear)

        player.Goto(at(0.5))
        system.Scene.Evaluate()
        assert abs(camera.FocalLength.Data - 35.0) < 1e-4, camera.FocalLength.Data
        hfov_wide, vfov_wide = _proj_fov_deg(fb, camera)
        expected_wide = 2.0 * math.degrees(math.atan(24.0 / (2.0 * 35.0)))
        assert abs(hfov_wide - expected_wide) < 0.05, (hfov_wide, expected_wide)

        player.Goto(at(1.0))
        system.Scene.Evaluate()
        assert abs(camera.FocusSpecificDistance.Data - 300.0) < 1e-4, camera.FocusSpecificDistance.Data
        assert abs(ap.Data - 5.4) < 1e-4, ap.Data

        player.Goto(at(1.5))
        system.Scene.Evaluate()
        assert abs(camera.FocalLength.Data - 85.0) < 1e-4, camera.FocalLength.Data
        hfov_tele, vfov_tele = _proj_fov_deg(fb, camera)
        expected_tele = 2.0 * math.degrees(math.atan(24.0 / (2.0 * 85.0)))
        assert abs(hfov_tele - expected_tele) < 0.05, (hfov_tele, expected_tele)
        assert hfov_wide > hfov_tele + 15.0 and vfov_wide > vfov_tele + 10.0
        print("PASS: device lens animation nodes, linear focal/focus/aperture curves, and projection FOV playback")
    finally:
        system.CurrentTake = original_take
        player.Goto(original_time)
        camera.FBDelete()
        take.FBDelete()


def check_lens_fbx_persistence(fb):
    system = fb.FBSystem()
    player = fb.FBPlayerControl()
    app = fb.FBApplication()
    assert app.FileNew()
    camera = fb.FBCamera("PersistedLensCam")
    camera.FrameSizeMode = fb.FBCameraFrameSizeMode.kFBFrameSizeFixedResolution
    camera.ResolutionMode = fb.FBCameraResolutionMode.kFBResolutionCustom
    camera.ResolutionWidth = 1280
    camera.ResolutionHeight = 720
    camera.FilmBackType = fb.FBCameraFilmBackType.kFBFilmBackCustom
    camera.FilmSizeWidth = 24.0 / 25.4
    camera.FilmSizeHeight = 13.5 / 25.4
    camera.ApertureMode = fb.FBCameraApertureMode.kFBApertureFocalLength
    camera.FocalLength.SetAnimated(True)
    camera.FocusDistanceSource = fb.FBCameraFocusDistanceSource.kFBFocusDistanceSpecificDistance
    camera.FocusSpecificDistance.SetAnimated(True)
    ap = camera.PropertyCreate("VCam Aperture", fb.FBPropertyType.kFBPT_double, "Number", True, True, None)
    ap.SetAnimated(True)

    def at(seconds):
        t = fb.FBTime()
        t.SetSecondDouble(seconds)
        return t

    camera.FocalLength.GetAnimationNode().KeyAdd(at(0.0), [24.0], fb.FBInterpolation.kFBInterpolationLinear)
    camera.FocalLength.GetAnimationNode().KeyAdd(at(2.0), [85.0], fb.FBInterpolation.kFBInterpolationLinear)
    camera.FocusSpecificDistance.GetAnimationNode().KeyAdd(at(0.0), [120.0], fb.FBInterpolation.kFBInterpolationLinear)
    camera.FocusSpecificDistance.GetAnimationNode().KeyAdd(at(2.0), [480.0], fb.FBInterpolation.kFBInterpolationLinear)
    ap.GetAnimationNode().KeyAdd(at(0.0), [2.0], fb.FBInterpolation.kFBInterpolationLinear)
    ap.GetAnimationNode().KeyAdd(at(2.0), [11.0], fb.FBInterpolation.kFBInterpolationLinear)

    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, "lens_anim.fbx")
        assert app.FileSave(path)
        assert app.FileNew()
        assert app.FileOpen(path)
        loaded = fb.FBFindModelByLabelName("PersistedLensCam")
        assert loaded is not None
        assert loaded.ApertureMode == fb.FBCameraApertureMode.kFBApertureFocalLength
        assert loaded.FocalLength.IsAnimated()
        assert loaded.FocusSpecificDistance.IsAnimated()
        loaded_ap = loaded.PropertyList.Find("VCam Aperture")
        assert loaded_ap is not None and loaded_ap.IsAnimatable() and loaded_ap.IsAnimated()

        player.Goto(at(0.0))
        system.Scene.Evaluate()
        hfov0, _ = _proj_fov_deg(fb, loaded)
        assert abs(loaded.FocalLength.Data - 24.0) < 1e-4

        player.Goto(at(1.0))
        system.Scene.Evaluate()
        assert abs(loaded.FocusSpecificDistance.Data - 300.0) < 1e-4
        assert abs(loaded_ap.Data - 6.5) < 1e-4

        player.Goto(at(2.0))
        system.Scene.Evaluate()
        hfov2, _ = _proj_fov_deg(fb, loaded)
        assert abs(loaded.FocalLength.Data - 85.0) < 1e-4
        assert hfov0 > hfov2 + 30.0
        loaded.FBDelete()
    print("PASS: animated focal length, focus distance, aperture, and projection FOV survive FBX save/load")


def sdk_matrix(fb, xyz, xzy):
    x, y, z = xyz
    ordered = (x, z, y) if xzy else (x, y, z)
    order = fb.FBRotationOrder.kFBXZY if xzy else fb.FBRotationOrder.kFBXYZ
    matrix = fb.FBMatrix()
    fb.FBRotationToMatrix(matrix, fb.FBVector3d(*ordered), order)
    return matrix


def check_rotation_order(fb, camera):
    for xzy in (True, False):
        camera.RotationOrder = (fb.FBModelRotationOrder.kFBEulerXZY if xzy
                                else fb.FBModelRotationOrder.kFBEulerXYZ)
        for yaw in (33, 89.99, 90.0, 90.01):
            angles = (7, yaw, -3)
            matrix = sdk_matrix(fb, angles, xzy)
            camera.SetMatrix(matrix)
            fb.FBSystem().Scene.Evaluate()
            actual = fb.FBVector3d()
            camera.GetVector(actual, fb.FBModelTransformationType.kModelRotation, False)
            if xzy or yaw < 90:
                assert max(abs(a - b) for a, b in zip(actual, angles)) < 0.001, list(actual)
            check = sdk_matrix(fb, actual, xzy)
            assert max(abs(a - b) for a, b in zip(matrix, check)) < 1e-8
    print("PASS: SDK rotation matrices and local XYZ camera channels agree for XZY and XYZ")


def check_curve_cleanup(fb, device):
    system = fb.FBSystem()
    player = fb.FBPlayerControl()
    original_take, original_time = system.CurrentTake, system.LocalTime
    original_loop = player.LoopStart, player.LoopStop
    original_snap = player.SnapMode
    camera = fb.FBCamera("Cleanup regression camera")
    take = fb.FBTake("Cleanup regression take")
    system.Scene.Takes.append(take)
    system.CurrentTake = take
    target = device.PropertyList.Find("Target Camera")
    auto_detach = device.PropertyList.Find("Auto Detach Interest")
    auto_detach.Data = False
    target.append(camera)
    camera.RotationActive = True

    def at(seconds):
        time = fb.FBTime()
        time.SetSecondDouble(seconds)
        return time

    def snapshot(curves):
        return [[(k.Time.Get(), k.Value, k.Interpolation, k.TangentMode, k.TangentWeightMode,
                  k.LeftDerivative, k.RightDerivative, k.LeftTangentWeight, k.RightTangentWeight)
                 for k in curve.Keys] for curve in curves]

    def curves(prop):
        return [node.FCurve for node in prop.GetAnimationNode().Nodes]

    def rotation_at(t):
        player.Goto(t)
        system.Scene.Evaluate()
        assert system.LocalTime.Get() == t.Get(), "Expected to evaluate the exact subframe key"
        matrix = fb.FBMatrix()
        # This unparented camera's world rotation includes its model rotation order.
        camera.GetMatrix(matrix, fb.FBModelTransformationType.kModelRotation, True)
        return list(matrix)

    def action(name):
        device.PropertyList.Find(name)()

    try:
        player.SnapMode = fb.FBTransportSnapMode.kFBTransportSnapModeNoSnap
        check_rotation_order(fb, camera)
        camera.RotationOrder = fb.FBModelRotationOrder.kFBEulerXZY
        camera.Rotation.SetAnimated(True)
        camera.Translation.SetAnimated(True)
        rot, pos = curves(camera.Rotation), curves(camera.Translation)
        # Include subframe ticks and a gap between the loop boundary and the outside keys.
        times = [at(t) for t in (0.75, 1, 1.25, 1.625, 2, 2.25)]
        times[3].Set(times[3].Get() + 37)
        wrap = (15, 179, -179, -177, -175, 25)
        for i, t in enumerate(times):
            values = (7, wrap[i], -3)
            for axis in range(3):
                rot[axis].KeyAdd(t, values[axis], fb.FBInterpolation.kFBInterpolationCubic,
                                 fb.FBTangentMode.kFBTangentModeBreak)
                pos[axis].KeyAdd(t, t.GetSecondDouble() * (axis + 1), fb.FBInterpolation.kFBInterpolationLinear)
        for i in range(len(times)):
            rot[1].KeySetRightDerivative(i, i + 0.75)
            rot[1].KeySetLeftDerivative(i, -i - 0.5)
            rot[1].KeySetRightTangentWeight(i, 0.25)
            rot[1].KeySetLeftTangentWeight(i, 0.125)
        raw, raw_pos = snapshot(rot), snapshot(pos)
        poses = [rotation_at(t) for t in times[1:-1]]
        for pose, yaw in zip(poses, wrap[1:-1]):
            expected = sdk_matrix(fb, (7, yaw, -3), True)
            assert max(abs(a - b) for a, b in zip(pose, expected)) < 1e-9
        player.LoopStart, player.LoopStop = times[1], times[-2]
        action("Clean Loop Range")
        cleaned = snapshot(rot)
        assert [k[1] for k in cleaned[1]] == [15, 179, 181, 183, 185, 25], cleaned[1]
        assert snapshot(pos) == raw_pos
        for before, after in zip(raw, cleaned):
            assert (before[0], before[-1]) == (after[0], after[-1])
            assert [k[0] for k in before] == [k[0] for k in after]
        for t, pose in zip(times[1:-1], poses):
            assert max(abs(a - b) for a, b in zip(rotation_at(t), pose)) < 1e-9

        undo = fb.FBUndoManager()
        system.CurrentTake = original_take
        undo.Undo()
        assert system.CurrentTake == original_take
        system.CurrentTake = take
        assert snapshot(curves(camera.Rotation)) == raw
        undo.Redo()
        assert snapshot(curves(camera.Rotation)) == cleaned
        action("Restore Raw")
        assert snapshot(curves(camera.Rotation)) == raw
        undo.Undo()
        assert snapshot(curves(camera.Rotation)) == cleaned
        undo.Redo()
        assert snapshot(curves(camera.Rotation)) == raw
        print("PASS: inclusive range unwrap, SDK camera poses, outside keys, native undo/redo and raw restore")

        pos = curves(camera.Translation)
        pos[1].KeyAdd(at(1.125), 2.25, fb.FBInterpolation.kFBInterpolationLinear)
        pos[1].KeyAdd(at(1.375), 48)
        raw_pos = snapshot(pos)
        samples = {tick: [curve.Evaluate(fb.FBTime(tick)) for curve in pos]
                   for axis in raw_pos for tick, *_ in axis if times[1].Get() <= tick <= times[-2].Get()}
        device.PropertyList.Find("CleanupReduceKeys").Data = True
        action("Clean Loop Range")
        result = snapshot(pos)
        assert len(result[1]) < len(raw_pos[1])
        assert all([k[0] for k in axis] == [k[0] for k in result[0]] for axis in result)
        for tick, raw_values in samples.items():
            for curve, value in zip(pos, raw_values):
                assert abs(curve.Evaluate(fb.FBTime(tick)) - value) <= CLEANUP_DEFAULTS["CleanupPosTolerance"]
        for before, after in zip(raw_pos, result):
            assert [k[:5] for k in (before[0], before[-1])] == [k[:5] for k in (after[0], after[-1])]
        action("Restore Raw")
        assert snapshot(pos) == raw_pos
        assert snapshot(curves(camera.Rotation)) == raw
        action("Clean Full Take")
        yaw = curves(camera.Rotation)[1]
        assert abs(yaw.Evaluate(times[2]) - 181) <= CLEANUP_DEFAULTS["CleanupRotTolerance"]
        assert all(abs(b.Value - a.Value) <= 180 for a, b in zip(yaw.Keys, list(yaw.Keys)[1:]))
        action("Restore Raw")
        assert snapshot(pos) == raw_pos
        assert snapshot(curves(camera.Rotation)) == raw
        print("PASS: staggered XYZ timestamps, reduction, full-take cleanup and exact raw restore")

        device.PropertyList.Find("CleanupReduceKeys").Data = False
        take.CreateNewLayer()
        take.SetCurrentLayer(1)
        camera.Rotation.SetAnimated(True)
        layer_curve = curves(camera.Rotation)[1]
        for t, value in zip(times[1:3], (-179, 179)):
            layer_curve.KeyAdd(t, value)
        action("Clean Loop Range")
        assert [k.Value for k in layer_curve.Keys] == [-179, -181]
        take.SetCurrentLayer(0)
        assert snapshot(curves(camera.Rotation)) == raw
        action("Restore Raw")
        assert take.GetCurrentLayer() == 0
        assert snapshot(curves(camera.Rotation)) == raw
        take.SetCurrentLayer(1)
        assert [k.Value for k in curves(camera.Rotation)[1].Keys] == [-179, 179]
        print("PASS: raw restore targets the original animation layer and preserves the active layer")

        take.GetLayer(1).Mute = True
        take.SetCurrentLayer(0)
        player.LoopStart, player.LoopStop = times[1:3]
        for xzy in (True, False):
            camera.RotationOrder = (fb.FBModelRotationOrder.kFBEulerXZY if xzy
                                    else fb.FBModelRotationOrder.kFBEulerXYZ)
            middle = 2 if xzy else 1
            first, last = [12, -4, 7], [12, -4, 7]
            first[middle], last[middle] = 89.99, 90.01
            alternate = [v + 180 for v in last]
            alternate[middle] = 180 - last[middle]
            rot = curves(camera.Rotation)
            for axis, curve in enumerate(rot):
                curve.KeySetValue(1, first[axis])
                curve.KeySetValue(2, alternate[axis])
            raw_matrix = rotation_at(times[2])
            action("Clean Loop Range")
            assert max(abs(curve.KeyGetValue(2) - v) for curve, v in zip(rot, last)) < 1e-5
            assert max(abs(a - b) for a, b in zip(rotation_at(times[2]), raw_matrix)) < 1e-9
        print("PASS: alternate gimbal branches preserve the evaluated XZY and XYZ camera rotations")
    finally:
        device.PropertyList.Find("CleanupReduceKeys").Data = False
        target.remove(camera)
        auto_detach.Data = True
        system.CurrentTake = original_take
        player.LoopStart, player.LoopStop = original_loop
        player.Goto(original_time)
        player.SnapMode = original_snap
        camera.FBDelete()
        take.FBDelete()


def check_binding(fb, device):
    system = fb.FBSystem()
    if device not in system.Scene.Devices:
        system.Scene.Devices.append(device)
    camera = fb.FBCamera("VCam regression camera")
    interest = fb.FBModelNull("VCam regression interest")
    try:
        camera.Interest = interest
        camera.Roll = 17.0
        auto_detach = device.PropertyList.Find("Auto Detach Interest")
        auto_detach.Data = False
        device.PropertyList.Find("Target Camera").append(camera)
        yield lambda: "rotation locked" in device.Information
        assert camera.Interest == interest

        auto_detach.Data = True
        yield lambda: camera.Interest is None
        assert camera.Roll == 0
        assert camera.RotationOrder == fb.FBModelRotationOrder.kFBEulerXZY
        for yaw in (89.99, 90.0, 90.01):
            matrix = fb.FBMatrix()
            fb.FBRotationToMatrix(matrix, fb.FBVector3d(7, -3, yaw), fb.FBRotationOrder.kFBXZY)
            camera.SetMatrix(matrix)
            system.Scene.Evaluate()
            actual = fb.FBVector3d()
            camera.GetVector(actual, fb.FBModelTransformationType.kModelRotation, False)
            assert max(abs(a - b) for a, b in zip(actual, (7, yaw, -3))) < 0.001, list(actual)
        print("PASS: Interest opt-out, automatic detach and local rotation through Ry = 90")
    finally:
        device.FBDelete()
        camera.FBDelete()
        interest.FBDelete()


def run_on_idle(fb, steps):
    system = fb.FBSystem()
    condition = next(steps)
    deadline = time.monotonic() + 5

    def tick(sender, event):
        nonlocal condition, deadline
        try:
            if condition():
                condition = next(steps)
                deadline = time.monotonic() + 5
            elif time.monotonic() >= deadline:
                raise AssertionError("Device did not update on UI idle")
        except StopIteration:
            system.OnUIIdle.Remove(tick)
        except BaseException:
            system.OnUIIdle.Remove(tick)
            steps.close()
            raise

    system.OnUIIdle.Add(tick)


if __name__ == "__main__":
    run()
