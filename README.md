# PhoneMonitor

**Biến điện thoại Android thành màn hình rời cho Windows qua cáp USB-C**, độ trễ thấp, nét, có cảm ứng.
*Turn an Android phone into a low-latency USB-C portable monitor for Windows.*

- 🖥️ **Mở rộng** (màn hình thứ 2 thật, tạo bằng driver ảo) hoặc **Nhân bản**
- ⚡ Xử lý hình hoàn toàn trên GPU (**zero-copy D3D11 → NVENC/AMF**), mã hóa ~4 ms
- 📊 Đo **độ trễ thật** từ PC đến màn điện thoại, biểu đồ FPS / băng thông
- 🎛️ Chỉnh trực tiếp khi đang chạy: độ phân giải, FPS (30–120), bitrate, ưu tiên độ trễ, H.264/HEVC
- 🔄 Ngang / Dọc / Dọc 180°
- 👆 Cảm ứng đa điểm hoặc chế độ chuột
- 🔌 Chạy ngầm ở khay hệ thống, khởi động cùng Windows: cắm cáp là lên hình

## Tải về & dùng

1. Vào **[Releases](../../releases)**, tải `PhoneMonitor-vX.Y.Z-windows-x64.zip`, giải nén ra một thư mục bất kỳ.
2. Trên điện thoại: **Cài đặt → Giới thiệu điện thoại → bấm 7 lần vào "Số bản dựng"**, rồi vào **Tùy chọn nhà phát triển → bật Gỡ lỗi USB**.
3. Cắm cáp USB-C, chạy `PhoneMonitor.exe`, bấm **Cho phép** trên điện thoại khi được hỏi.
4. App tự cài `PhoneMonitor.apk` lên điện thoại và tự lên hình.

> [!IMPORTANT]
> **Chế độ Mở rộng** cần driver màn hình ảo **SudoVDA** (SudoMaker Virtual Display Adapter). Cách dễ nhất là cài [Apollo](https://github.com/ClassicOldSong/Apollo/releases), driver được cài kèm. Không có driver thì app vẫn chạy được ở chế độ **Nhân bản**.

File `PhoneMonitor-vX.Y.Z.apk` trong Releases dùng khi muốn cài app Android bằng tay (không bắt buộc).

### Cài đặt khuyên dùng
| | |
|---|---|
| Độ phân giải | 1080p (chữ to, nhẹ) |
| FPS | bằng tần số quét điện thoại (60/90/120); đặt cao hơn **không** mượt hơn mà chỉ tăng trễ |
| Ưu tiên | Siêu thấp |
| Codec | H.264 |
| Bitrate | 20–30 Mbps |

## Yêu cầu
- Windows 10/11 x64, GPU NVIDIA (NVENC) hoặc AMD (AMF) để chạy đường GPU; Intel / GPU khác vẫn chạy được qua đường CPU.
- Android 6.0+.
- Cáp USB-C truyền dữ liệu (USB 3.x tốt hơn).

## Kiến trúc
```
Windows (C++)                                                   Android (Java)
DXGI Desktop Duplication ─► D3D11 texture ─► NVENC (H.264/HEVC) ─► adb forward ─► LocalSocket ─► MediaCodec
   ▲  màn ảo SudoVDA            (zero-copy, không qua RAM)          (USB-C)         low-latency, chỉ hiện khung mới nhất
   └──── InjectTouchInput ◄─────────── cảm ứng đa điểm + ACK đo độ trễ ◄──────────────────────── SurfaceView
```

## Build từ mã nguồn
```powershell
powershell -ExecutionPolicy Bypass -File setup.ps1   # lần đầu: cài VS Build Tools, CMake, JDK 17, Android SDK, tải FFmpeg/ImGui/Gradle
powershell -ExecutionPolicy Bypass -File build.ps1   # build -> dist\ và release\
```
APK được ký bằng `android/release.keystore` + `android/keystore.properties` (không có trong repo). Không có 2 file này thì build ký bằng khóa debug. App trên Windows tự gỡ và cài lại nếu chữ ký khác.

## Giấy phép
Mã nguồn: MIT (xem [LICENSE](LICENSE)). Thành phần bên thứ ba: [THIRD_PARTY.md](THIRD_PARTY.md) (FFmpeg LGPL, Dear ImGui MIT, Android platform-tools).
