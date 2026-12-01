# AudioPlaybackConnector

[English](README.md) | **简体中文**

AudioPlaybackConnector 让 Windows 电脑接收手机、平板等兼容设备通过蓝牙发送的媒体音频。你可以用电脑内置扬声器或外接音响播放手机上的音乐、播客和视频声音，也可以用同一副耳机同时听手机和电脑的声音。

程序使用 Windows 的蓝牙音频接收功能（A2DP），通过 Windows 当前的默认播放设备输出。支持 Windows 10 2004 及更新版本，包括 Windows 10 22H2。[微软蓝牙音频接收文档](https://learn.microsoft.com/zh-cn/windows/apps/develop/media-playback/enable-remote-audio-playback)

## 使用方法

1. 在 Windows **设置 → 设备 → 蓝牙和其他设备**中，将手机与电脑配对。
2. 在 Windows **设置 → 系统 → 声音**中，选择想用的输出，比如电脑扬声器、外接音响或耳机。使用蓝牙音响或蓝牙耳机时，先把它连接到电脑。如果 Windows 10 列出了 **Stereo**（立体声）输出，就选这一项。
3. 运行 `AudioPlaybackConnector64.exe`（标准 64 位电脑）。左键或右键单击通知区域的图标，确认「默认媒体输出」是刚选的设备。只有一台可用设备时，点**连接手机**。有多台时，在同一菜单中选择要连接的设备。
4. 在手机上播放音乐、播客或视频。如需选择媒体输出，请在手机上选**这台电脑**。如果电脑也在播放声音，两路音频可以从同一个输出设备播放。

程序在通知区域运行。图标折叠时可点 **^**，或再次运行程序打开菜单。所有操作都在一级菜单里。连接状态变化时，打开的菜单会自动更新，连接成功后即可点**暂停接收**。

- **开机自启**默认关闭。勾选后，登录当前 Windows 账户时会启动程序。
- **启动时自动连接手机**默认开启。首次手动连接成功后，程序会将这台手机保存为首选设备。之后每次启动只尝试连接这台手机。首选设备和自动连接设置保存在程序旁的 `AudioPlaybackConnector.json`。
- **暂停接收**只在电脑端静音手机音频，蓝牙连接和手机上的播放会继续。点**恢复接收**即可重新听到手机声音。
- **断开手机**会关闭该手机的蓝牙音频连接并取消重试。意外断线或暂时超时仍会按 3 秒、10 秒、30 秒退避重试。在等待首选手机重连时，可以点**立即重连**。

## 排查

- 如果**列表里没有手机**，在 Windows 蓝牙设置中确认手机已配对，然后重新打开列表。程序会列出 Windows 识别到的蓝牙媒体音源。
- 如果托盘显示**等待重连或连接失败**，让手机保持蓝牙开启，在手机的媒体输出中选电脑，或在托盘菜单中重试连接。
- 如果**连接后听不到手机或电脑的声音**，先确认手机的媒体输出选的是电脑，再检查托盘菜单里的「默认媒体输出」是否为想用的音响或耳机。要同时听两路声音，也要确认电脑应用使用同一个输出。
- 如果**手机声音偏小**，播放时先调高手机发往电脑的媒体音量，再用托盘菜单的**音量混合器**查看手机音频会话（通常带有 `A2DP SNK`）。如果该会话已到 100%，可以稍微调高当前输出设备的总音量，再单独调低电脑应用，以平衡两路声音。
- 如果**蓝牙耳机开麦后声音中断或变差**，Windows 10 可能已切到 **Hands-Free** 模式。要在通话时保持立体声，可在通话应用里把输入设为电脑内置麦克风或 USB 麦克风。[微软蓝牙音频说明](https://learn.microsoft.com/zh-cn/windows-hardware/drivers/bluetooth/bluetooth-classic-audio)

## 本地构建

需要 Visual Studio 2022 的「使用 C++ 的桌面开发」工作负载、MSVC v143、Windows SDK 10.0.26100.0 与 Python 3。在 VS 2022 开发者 PowerShell 中执行：

```powershell
python -m pip install -r translate/requirements.txt
python translate/gen_rc.py
msbuild AudioPlaybackConnector.sln /restore /p:RestorePackagesConfig=true /p:Configuration=Release /p:Platform=x64
```

64 位程序位于 `x64/Release/AudioPlaybackConnector64.exe`。交叉构建 ARM64 或 32 位 ARM 需要对应的 MSVC 工具，32 位 ARM 使用 Windows SDK 10.0.22621.0。
