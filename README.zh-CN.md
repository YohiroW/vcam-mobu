# 让 Unreal VCam 驱动 MotionBuilder 相机

[English](README.md) · **简体中文**

用手机或平板操控 Autodesk MotionBuilder 里的相机。Windows 网关把相机画面实时传回移动设备，你可以边看画面边走位、构图、跟焦，并把相机动画直接录进 MotionBuilder 的 Take。

![VCam 取景器中的三维模型，画面两侧是焦距和对焦拨轮，下方是摇杆，右侧是录制键](image/dcc_view.jpg)

## 从源码构建

如果你下载的是源码，在仓库根目录运行 `.\build.cmd -MobuVersion 2026`，将 `2026` 换成你的 MotionBuilder 版本。构建指南也说明了如何生成安装所需的 Windows ZIP 包。[构建依赖、测试与打包（英文）](docs/BUILD.md)

## 使用方法

电脑需要安装 Windows x64、MotionBuilder 2024、2025 或 2026，以及 Microsoft Visual C++ x64 运行库。将电脑和移动设备连到同一局域网的同一子网，在移动设备上安装 Epic 的 **Unreal VCam** 应用。[App Store](https://apps.apple.com/us/app/unreal-vcam/id1547309663) · [Google Play](https://play.google.com/store/apps/details?id=com.epicgames.live_link_vcam)

1. **安装插件。** 关闭 MotionBuilder，将 `UnrealVCam-Mobu-<version>-win64.zip` 完整解压到固定目录，打开 `vcam_launcher.exe`。在「安装与 MotionBuilder」中选择对应年份，点击「安装 MoBu 插件」。选择「用户目录」时，安装后需要注销并重新登录 Windows。同时使用多个 MotionBuilder 版本时，请选「系统目录」。
2. **启动网关。** 「WS 端口」可以保留默认值 `8080`，也可以指定其他固定端口。点击「配置防火墙」，确认 Windows 的授权提示，再点击「启动网关」。
3. **绑定相机。** 打开场景，从 **Asset Browser → Templates → Devices** 将 **Unreal VCam** 拖入场景。在设备面板点击 **Create VCam Camera**，或在 **Target Camera** 中选择已有相机。打开 **Online** 和 **Live**，并在 **Navigator → System** 中勾选 **Always Refresh Viewer**。
4. **连接并取景。** 在移动设备上打开 Unreal VCam，选择网关（默认名称为 `MobuVCam`），或手动输入启动器显示的局域网 `IP:端口`。移动设备时，绑定的相机应随之移动，设备上的取景画面也应同步更新。
5. **录制一条 Take。** 在移动设备上点 **REC** 开始运镜，再点一次结束录制。在 MotionBuilder 中关闭 **Live**，拖动当前 Take 的时间线即可回看刚录下的相机动画。

## 故障排查

**切到其他窗口后，VCam 画面中断。** 在 MotionBuilder 的 **Navigator → System** 中勾选 **Always Refresh Viewer**。插件在 Viewer 渲染完一帧后采集画面，Viewer 进入空闲状态时，实时画面就会中断。在 Profiling Center 点击 **Save User Settings**，下次启动时也会保留该设置。[Autodesk Profiling Center 文档](https://help.autodesk.com/cloudhelp/2025/ENU/MotionBuilder-Reference/files/MotionBuilder-Windows/GUID-49241A0A-F330-49B1-A041-1113A478F5BB.html)

**手机只显示测试图案。** 这说明手机已收到网关的视频。检查启动器的「视频源」是否为 `auto` 或 `mobu`，再确认 MotionBuilder 设备已打开 **Online** 和 **Live**，并已选定 **Target Camera**。

## 参考文档（英文）

- [相机操作、录制与动画曲线清理](docs/CAMERA.md)
- [网关参数、网络配置、日志与插件 API](docs/GATEWAY.md)
- [系统架构与通信协议](docs/ARCHITECTURE.md)
