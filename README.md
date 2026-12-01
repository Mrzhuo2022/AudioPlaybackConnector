# AudioPlaybackConnector

**English** | [简体中文](README.zh_CN.md)

AudioPlaybackConnector lets a Windows PC receive Bluetooth media audio from a phone, tablet, or other compatible source. Play your phone's music, podcasts, or videos through the PC's built-in speakers or an external sound system, or listen to your phone and PC together through the same headphones.

The app uses Windows Bluetooth audio reception (A2DP) and plays the incoming audio through the default Windows output. Requires Windows 10 version 2004 or later, including Windows 10 22H2. [Microsoft Bluetooth audio reception documentation](https://learn.microsoft.com/en-us/windows/apps/develop/media-playback/enable-remote-audio-playback)

## Getting started

1. In **Settings → Devices → Bluetooth & other devices**, pair your phone with the PC.
2. In **Settings → System → Sound**, select the speakers, external sound system, or headphones you want to use. If you're using Bluetooth speakers or headphones, connect them to the PC. On Windows 10, select their **Stereo** output if it appears.
3. Run `AudioPlaybackConnector64.exe` on a standard 64-bit PC. Left- or right-click the notification icon and check that **Default media output** shows the device you selected. Choose **Connect phone** if there's a single source. If Windows finds multiple sources, pick one from the same menu.
4. Play music, a podcast, or a video on your phone. If you need to choose its media output, select your **PC**. If the PC is playing audio too, you can hear both through the same output.

The app runs in the notification area. If Windows hides the icon, click **^** or launch the app again to open its menu. Every action is on the same level. The open menu refreshes when the connection changes, so **Pause reception** appears as soon as the phone connects.

- **Start with Windows** is off by default. Turn it on to launch the app when you sign in to your Windows account.
- **Connect phone on startup** is on by default. After a successful manual connection, the app saves that phone as your preferred device. On later launches, it tries to connect to that phone. The app stores the preferred device and auto-connect setting in `AudioPlaybackConnector.json` beside the executable.
- **Pause reception** mutes the phone audio on the PC. Bluetooth and playback on the phone continue. Select **Resume reception** to hear the phone again.
- **Disconnect phone** closes that phone's Bluetooth audio connection and cancels its retries. After an unexpected disconnect or a temporary timeout, the app still retries after 3, 10, and 30 seconds. Use **Reconnect now** while waiting for the preferred phone.

## Troubleshooting

- If **your phone is missing from the list**, confirm that it is paired in Windows Bluetooth Settings, then reopen the device list. The list shows the Bluetooth media sources Windows discovers.
- If the app is **waiting to reconnect or the connection failed**, keep Bluetooth on, select the PC in the phone's media output menu, or retry from the tray menu.
- If **phone or PC audio is missing after connecting**, check that the phone sends media to the PC and that **Default media output** shows the speakers or headphones you want to use. To hear both sources, check that the PC app uses the same output.
- If **phone audio is quiet**, raise the media volume on your phone while audio is playing. Use **Volume Mixer** to check the phone session, usually labeled with `A2DP SNK`. If the phone session is already at 100%, raise the output device volume a little and lower individual PC apps in the mixer to balance the two sources.
- If **Bluetooth headphone audio cuts out or sounds worse when the mic is in use**, Windows 10 may have switched to **Hands-Free** mode. Select the PC's built-in microphone or a USB microphone as your call app's input to keep stereo playback. [Microsoft Bluetooth audio documentation](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/bluetooth-classic-audio)

## Build from source

Install Visual Studio 2022 with **Desktop development with C++**, MSVC v143, Windows SDK 10.0.26100.0, and Python 3. Run these commands from Developer PowerShell for VS 2022.

```powershell
python -m pip install -r translate/requirements.txt
python translate/gen_rc.py
msbuild AudioPlaybackConnector.sln /restore /p:RestorePackagesConfig=true /p:Configuration=Release /p:Platform=x64
```

The x64 executable is at `x64/Release/AudioPlaybackConnector64.exe`. Cross-compiling for ARM64 or 32-bit ARM requires the corresponding MSVC toolset. The 32-bit ARM configuration uses Windows SDK 10.0.22621.0.
