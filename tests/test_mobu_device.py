"""Run with mobupy for device metadata, or in MotionBuilder's Python Editor for camera binding too."""

import json
import os
import tempfile
import time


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
    name = device.Name
    app = fb.FBApplication()
    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, "bookmarks.fbx")
        assert app.FileSave(path)
        assert app.FileNew()
        assert app.FileOpen(path)
        loaded = next(d for d in fb.FBSystem().Scene.Devices if d.Name == name)
        assert json.loads(loaded.PropertyList.Find("Bookmarks JSON").Data) == saved
        loaded.FBDelete()
    print("PASS: bookmark collection and selection survive FBX save/load")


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
