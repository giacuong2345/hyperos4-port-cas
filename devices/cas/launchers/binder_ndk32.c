/*
 * libbinder_ndk 32-bit giữ chỗ cho dịch vụ Miracast của vendor.
 *
 * Hai thư viện kiểu dữ liệu đồ hoạ của VNDK 30 liên kết libbinder_ndk để đóng gói
 * parcel AIDL. Dịch vụ Miracast chỉ nói HIDL nên không bao giờ gọi các hàm này, còn
 * bản thật thì kéo theo cả framework 32-bit mà HyperOS 4 đã bỏ. Mọi hàm báo
 * STATUS_INVALID_OPERATION thay vì giả vờ thành công.
 */
#define STUB(name) \
    __attribute__((visibility("default"))) int name(void); \
    int name(void) { return -38; }

STUB(AParcel_getDataPosition)
STUB(AParcel_setDataPosition)
STUB(AParcel_readFloat)
STUB(AParcel_readInt32)
STUB(AParcel_readInt32Array)
STUB(AParcel_readInt64)
STUB(AParcel_readParcelFileDescriptor)
STUB(AParcel_readParcelableArray)
STUB(AParcel_readString)
STUB(AParcel_writeFloat)
STUB(AParcel_writeInt32)
STUB(AParcel_writeInt32Array)
STUB(AParcel_writeInt64)
STUB(AParcel_writeParcelFileDescriptor)
STUB(AParcel_writeParcelableArray)
STUB(AParcel_writeString)

/*
 * liblog 32-bit của ROM gốc mới hơn libc++ của VNDK 30 và cần thêm đúng hàm này
 * (std::__1::__libcpp_verbose_abort). libc++ chỉ gọi nó khi sắp dừng chương trình.
 */
__attribute__((visibility("default"), noreturn)) void
_ZNSt3__122__libcpp_verbose_abortEPKcz(const char *format, ...);
void _ZNSt3__122__libcpp_verbose_abortEPKcz(const char *format, ...) {
    (void)format;
    __builtin_trap();
}
