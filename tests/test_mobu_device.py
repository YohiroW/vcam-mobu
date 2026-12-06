"""Run with mobupy for cleanup and persistence, or in the Python Editor for live binding too."""

import json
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
        check_curve_cleanup(fb, device)
    except BaseException:
        device.FBDelete()
        raise
    if fb.FBApplication().ApplicationState == fb.FBApplicationState.kFBInteractive:
        run_on_idle(fb, check_binding(fb, device))
    elif fresh_standalone:
        check_bookmark_persistence(fb, device)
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
        matrix = fb.FBMatrix()
        # This unparented camera's world rotation includes its model rotation order.
        camera.GetMatrix(matrix, fb.FBModelTransformationType.kModelRotation, True)
        return list(matrix)

    def action(name):
        device.PropertyList.Find(name)()

    try:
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
