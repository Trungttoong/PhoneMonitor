# Third-party components

PhoneMonitor bundles / uses the following third-party software:

| Component | License | Notes |
|---|---|---|
| [FFmpeg](https://ffmpeg.org) (libavcodec, libavutil, libswscale, libswresample) | LGPL 2.1+ | Unmodified shared LGPL build from [FFmpeg-Builds](https://github.com/FFmpeg-Builds/FFmpeg-Builds), dynamically linked (the `*.dll` files). You can replace these DLLs with your own compatible build. |
| [Dear ImGui](https://github.com/ocornut/imgui) | MIT | User interface |
| [libusb](https://libusb.info) (`libusb-1.0.dll`) | LGPL 2.1+ | Raw USB bulk transfer (Android Open Accessory / AOA), dynamically linked |
| [Android SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools) (`adb.exe`, `AdbWinApi.dll`, `AdbWinUsbApi.dll`) | Android SDK License / Apache 2.0 | USB connection to the phone |
| SudoVDA IOCTL protocol ([SudoMaker/SudoVDA](https://github.com/SudoMaker/SudoVDA)) | — | Only the public driver interface is used; the driver itself is **not** bundled and must be installed separately (e.g. via Apollo). |
