# hyperos4-port-cas

Port **HyperOS 4 (Android 17)** lên **Xiaomi Mi 10 Ultra (cas, SM8250)**.

> ⚠️ **Thử nghiệm.** Chưa có bản build nào được kiểm tra trên máy thật.
> Flash sai có thể mất dữ liệu hoặc phải cứu bằng fastboot. Luôn sao lưu trước.

## Cách hoạt động

| Lấy từ | Phân vùng |
|---|---|
| **ROM nguồn** (OTA HyperOS 4 của máy khác, có `payload.bin`) | `system`, `system_ext`, `product`, `mi_ext` |
| **ROM gốc** (ROM đang chạy được trên cas, vd. bản port HyperOS 3) | `vendor`, `odm` (giữ nguyên), VNDK apex, `device_features`, `displayconfig`, overlay của cas |
| **Máy đang chạy** | boot/kernel **không bị ghi đè**: giữ kernel [Streak](https://github.com/giacuong2345/android_kernel_xiaomi_hyperos3) |

Quy trình (`scripts/port.sh`):
1. Tải 2 ROM.
2. Lấy ảnh phân vùng (`payload.bin`, `super.img` hoặc `*.img`).
3. Giải nén EROFS.
4. Vá: đổi tên thiết bị trong `build.prop`, thêm VNDK apex từ ROM gốc, chép file riêng của cas, cập nhật `fs_config`/`file_contexts`, **kiểm tra an toàn**.
5. Đóng gói lại EROFS (`lz4hc`).
6. Tạo `super.img` (sparse) bằng `lpmake`.
7. Xuất `out/HyperOS4_<phiên bản>_cas_<ngày>/` gồm `super.img`, `flash_fastboot.sh`, `SHA256SUMS`, `port_info.txt`.

## Chạy

### Trên GitHub Actions
**Actions → Port HyperOS 4 -> cas → Run workflow**, điền:
- `base_rom_url`: link ROM gốc của cas.
- `port_rom_url`: link OTA HyperOS 4 nguồn.
- `super_size` (tuỳ chọn): kích thước phân vùng super, tính bằng byte.

Kết quả nằm trong mục *Artifacts* của lần chạy.

### Chạy tay (Ubuntu 24.04 x86_64, cần khoảng 40 GB trống)
```sh
bash tools/setup_tools.sh
BASE_ROM=/đường/dẫn/base.zip PORT_ROM=/đường/dẫn/hyperos4.zip bash scripts/port.sh
```

### Flash
```sh
cd out/HyperOS4_*_cas_*/
bash flash_fastboot.sh     # kiểm tra máy là cas, chỉ ghi phân vùng super
```
Lần đầu chuyển từ ROM khác **bắt buộc** xoá dữ liệu (script sẽ hỏi).

## Trước khi build lần đầu

Chạy trên điện thoại để lấy thông số thật của cas, rồi điền vào `devices/cas/device.conf` (các dòng `TODO`):
```sh
adb push tools/collect_device_info.sh /data/local/tmp/
adb shell su -c sh /data/local/tmp/collect_device_info.sh
```
Script chỉ đọc thông tin, không ghi gì vào máy.

## Nguyên tắc an toàn

Dự án **cố ý không có** các tuỳ chọn sau. `scripts/safety_check.py` dừng build nếu phát hiện chúng:
- tắt mã hoá dữ liệu (fstab giữ nguyên từ vendor của cas);
- tắt AVB/vbmeta;
- bỏ kiểm tra chữ ký APK;
- `ro.adb.secure=0`, ADB qua TCP, khoá ADB cài sẵn, `ro.debuggable=1`, SELinux permissive.

## Yêu cầu kernel cho Android 17

Kernel Streak (4.19.325) đã có `CONFIG_BPF_LSM`, `CONFIG_EROFS_FS`, `CONFIG_ANDROID_VENDOR_HOOKS` và syscall `epoll_pwait2`.

Rủi ro đã biết: `NetBpfLoad` của Android 17 có kiểm tra phiên bản kernel tối thiểu. Nếu mạng không chạy, lấy log `NetBpfLoad`/`netd` để backport đúng phần còn thiếu vào kernel. Dự án **không** giả chuỗi phiên bản kernel.

## Tham khảo
- [ROCK-VK/thyme-hyperos4-port](https://github.com/ROCK-VK/thyme-hyperos4-port): HyperOS 4 trên Mi 10S (cùng chip SM8250).
- [yudharn/Porting-HyperOS-Marble](https://github.com/yudharn/Porting-HyperOS-Marble): pipeline port tự động cho Poco F5.
- [xhf0713/xiaomi-mi11-venus-hyperos4](https://github.com/xhf0713/xiaomi-mi11-venus-hyperos4): HyperOS 4 trên Mi 11.

Mã nguồn trong repo này được viết riêng, không sao chép từ các dự án trên.
