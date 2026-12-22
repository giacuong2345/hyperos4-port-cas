# hyperos4-port-cas

Port **HyperOS 4 (Android 17)** lên **Xiaomi Mi 10 Ultra (cas, SM8250)**.

> ⚠️ **Thử nghiệm.** Chưa có bản build nào được kiểm tra trên máy thật.
> Flash sai có thể mất dữ liệu hoặc phải cứu bằng fastboot. Luôn sao lưu trước.

## Cách hoạt động

| Lấy từ | Phân vùng |
|---|---|
| **ROM nguồn** (OTA HyperOS 4 của máy khác, có `payload.bin`) | `system`, `system_ext`, `product`, `mi_ext` |
| **ROM gốc** (ROM đang chạy được trên cas, vd. bản port HyperOS 3) | `vendor`, `odm` (sửa bằng `scripts/legacy_vendor.py`), VNDK apex, `MiuiCamera`, `device_features`, `displayconfig`, overlay của cas |
| **Máy đang chạy** | boot/kernel **không bị ghi đè**: giữ kernel [Streak](https://github.com/giacuong2345/android_kernel_xiaomi_hyperos3) |

Quy trình (`scripts/port.sh`):
1. Tải 2 ROM và gói kernel Streak.
2. Lấy ảnh phân vùng. Thay kernel Streak (`Image`, `dtb`, `dtbo`) vào `boot.img` của ROM gốc bằng `magiskboot`.
3. Giải nén EROFS.
4. Vá: đổi tên thiết bị trong `build.prop`, thêm VNDK apex từ ROM gốc, chép file riêng của cas, xử lý `mi_ext`, cập nhật `fs_config`/`file_contexts`, **kiểm tra an toàn**.
5. Đóng gói lại EROFS (`lz4hc`).
6. Tạo `super.img` (sparse) bằng `lpmake`.
7. Xuất **zip flash qua TWRP/OrangeFox** `out/HyperOS4_<phiên bản>_cas_<ngày>.zip`, gồm `boot` (kernel Streak), `dtbo`, `vbmeta`, `vbmeta_system` và `super`.

## Chạy

### Trên GitHub Actions
**Actions → Port HyperOS 4 -> cas → Run workflow**, điền:
- `base_rom_url`: link ROM gốc của cas, vd. `https://downloads.sourceforge.net/project/mi-10-ultra-roms/HyperOS/HyperOS3.0.3.0_CAS_Global.zip`.
- `port_rom_url`: link OTA HyperOS 4 nguồn.
- `kernel_run_id` (tuỳ chọn): lần build kernel Streak cần dùng. Để trống = bản build thành công mới nhất cho cas; `none` = giữ kernel của ROM gốc.
- `super_size` (tuỳ chọn): kích thước phân vùng super, tính bằng byte.

Kết quả nằm trong mục *Artifacts* của lần chạy.

### Chạy tay (Ubuntu 24.04 x86_64, cần khoảng 40 GB trống)
```sh
bash tools/setup_tools.sh
BASE_ROM=/đường/dẫn/base.zip PORT_ROM=/đường/dẫn/hyperos4.zip bash scripts/port.sh
```

### Flash (TWRP/OrangeFox)
1. Chép file zip vào bộ nhớ máy, vào TWRP, **Install** → chọn zip → vuốt để flash.
2. **Cài đè từ bản HyperOS 3 (Cool Global303):** trình cài đặt không đụng vào data, chỉ Wipe Cache/Dalvik rồi Reboot System. Chưa thử trên máy thật; bản port tương tự cho thyme chỉ lên được sau khi xoá data và metadata, nên phải backup trước.
3. **Cài sạch (từ ROM khác):** Wipe → Format Data → gõ `yes` → Reboot System.

Trình cài đặt trong zip:
- Kiểm tra máy là `cas` và kích thước phân vùng khớp.
- Kiểm tra header từng ảnh trước khi ghi.
- **Không bao giờ ghi vào `userdata`/`metadata`.**
- Xoá `package_cache` và `dalvik-cache` sau khi cài.

Trình cài đặt lấy từ ROM HyperOS 3 "Cool Global303" (giấy phép MIT, xem `recovery/NOTICE.txt`), chỉ đổi dòng tiêu đề và cách đóng gói.

## Thông số cas (`devices/cas/device.conf`)

| Thông số | Giá trị | Nguồn |
|---|---|---|
| Kích thước super | `9126805504` byte (8,5 GiB) | LineageOS `sm8250-common` BoardConfigCommon.mk; trùng với bản port cho thyme và venus |
| Nhóm phân vùng | `qti_dynamic_partitions`, `9122611200` byte (super − 4 MiB) | như trên |
| Phân vùng logic gốc | `system system_ext product odm vendor`, **không có `mi_ext`** | như trên |
| Kiểu slot | A-only (2 metadata slot, không hậu tố `_a`) | `/dev/block/by-name/boot` trên máy không có `_a` |
| Mã hoá `/data` | FBE (`fileencryption=ice,wrappedkey`) | `fstab.qcom`; pipeline không sửa |
| API lúc xuất xưởng | 29 (Android 10) | cas `device.mk` |

**`mi_ext`:** HyperOS 4 có phân vùng `mi_ext`, cas thì không. Mặc định (`MI_EXT_MODE=auto`), nếu ROM gốc không có `mi_ext.img`, nội dung `mi_ext/{product,system,system_ext}` được gộp vào phân vùng tương ứng (giữ quyền và nhãn SELinux). Các prop trong `mi_ext/etc/build.prop` được thêm vào cuối `product/etc/build.prop`.

### Kiểm tra lại trên máy (nên làm)
Các số trên lấy từ cây nguồn LineageOS, chưa đo trực tiếp trên máy. Khi có máy, chạy lệnh dưới để đối chiếu:
```sh
adb push tools/collect_device_info.sh /data/local/tmp/
adb shell su -c sh /data/local/tmp/collect_device_info.sh
```
Script chỉ đọc thông tin, không ghi gì vào máy.

## Chọn ROM nguồn
- Nên dùng máy **Snapdragon** đã có HyperOS 4 chính thức. Bản port cho thyme (cùng chip SM8250) dùng **Xiaomi 18 Pro Max (`madrid`)**. Đã thử **Xiaomi 15 (`dada`) Global** (Snapdragon 8 Elite), OTA đầy đủ `OS4.0.2.0.XOCMIXM`. Tránh các máy dùng chip XRING của Xiaomi.
- Nhập link OTA đầy đủ (full OTA, có `payload.bin`), không dùng OTA gia tăng.

- **`dada` trên vendor gốc của cas: đã build được, chưa chạy thử trên máy.** System của `dada` chỉ có 64-bit, vendor cas dùng VNDK 30, sepolicy 30.0 và vài dịch vụ 32-bit. `scripts/legacy_vendor.py` nối hai bên:
  - thêm VNDK 30, bảng ánh xạ SELinux 30.0, nhãn và luật `/dev/ion` (chỉ những luật ROM gốc đã có);
  - thay dịch vụ âm thanh và Codec2 32-bit bằng bản 64-bit (`devices/cas/launchers`), kèm bộ lọc syscall arm64;
  - bỏ dịch vụ chỉ có 32-bit: **Miracast, SIM ảo Xiaomi, OMX, MediaCas, antdtx**.
- `scripts/compat_check.py` biên dịch luật SELinux như `init` làm và dừng build nếu ROM chắc chắn không khởi động được. Các zip `dada` build trước khi có bước này: **không flash**.
- Kernel 4.19 thấp hơn mức 5.10 của bộ nạp BPF Android 17. Kernel Streak báo `5.15.207` cho riêng `netbpfload`, `bpfloader`, `netd`, `uprobestats` nên qua được bước kiểm tra phiên bản. Đã thử trong máy ảo với kernel Streak: các chương trình BPF của mạng nạp được và `netd` chạy; vài chương trình đo đạc tuỳ chọn của Xiaomi không nạp được vì kernel không có BTF.
- Vân tay dưới màn hình: dịch vụ `cas-fod` của ROM gốc được mang sang kèm luật SELinux, đổi điều kiện phiên bản từ SDK 35 sang SDK 37. Chưa thử trên máy thật.
- App bỏ để giảm dung lượng nằm trong `scripts/debloat.txt`.

## Điểm chưa kiểm chứng
- `tools/setup_tools.sh` tải công cụ từ `toraidl/hyperos_port` (ghim theo commit) và `payload-dumper-go` 1.3.0. Lần chạy workflow đầu tiên sẽ cho biết các nguồn này có tải được không.
- `extract.erofs -x` được giả định ghi `config/<phân vùng>_fs_config` và `config/<phân vùng>_file_contexts`.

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
