// Bản 64-bit của /vendor/bin/hw/vendor.qti.media.c2@1.0-service (giải mã/mã hoá
// video bằng phần cứng). Thư viện 64-bit có sẵn trong vendor, xem audio_service.cpp.
#include <memory>
#include <new>
#include <signal.h>
#include <string>

// libc++ của VNDK 30 chưa có hàm này
#include <cstdlib>
namespace std { inline namespace __1 {
void __libcpp_verbose_abort(const char*, ...) { abort(); }
} }

#include "vpp_filter.h"

extern "C" int __android_log_print(int, const char*, const char*, ...);

class C2ComponentStore;
namespace qc2 {
struct QC2ComponentStore { static std::shared_ptr<C2ComponentStore> Get(); };
}
namespace android {
void SetUpMinijail(const std::string&, const std::string&);
struct RefBase { void incStrong(const void*) const; };
namespace hardware {
void configureRpcThreadpool(size_t, bool);
void joinRpcThreadpool();
}
}  // namespace android

struct Sp { void* p; ~Sp() {} };
extern "C" Sp binderInit(const char*) __asm__("_ZN7android12ProcessState14initWithDriverEPKc");
extern "C" void binderStart(void*) __asm__("_ZN7android12ProcessState15startThreadPoolEv");
extern "C" void storeCtor(void*, const std::shared_ptr<C2ComponentStore>&) __asm__(
    "_ZN7android8hardware5media2c24V1_05utils14ComponentStoreC1ERKNSt3__110shared_ptrI16C2ComponentStoreEE");
extern "C" int storeRegister(void*, const std::string&) __asm__(
    "_ZN7android8hardware5media2c24V1_015IComponentStore17registerAsServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEE");

#define TAG "vendor.qti.media.c2@1.0-service"

int main() {
    signal(SIGPIPE, SIG_IGN);
    android::SetUpMinijail("/vendor/etc/seccomp_policy/codec2.vendor.base-arm64.policy",
                           "/vendor/etc/seccomp_policy/codec2.vendor.ext-arm64.policy");
    Sp vnd = binderInit("/dev/vndbinder");
    binderStart(vnd.p);
    android::hardware::configureRpcThreadpool(8, true);

    // Đối tượng sống suốt đời tiến trình. Kích thước thật nằm trong thư viện
    // đóng nên cấp dư; không bao giờ giải phóng.
    alignas(16) static char mem[16384];
    static std::shared_ptr<C2ComponentStore> impl = qc2::QC2ComponentStore::Get();
    if (!impl) {
        __android_log_print(6, TAG, "Cannot create Codec2's IComponentStore default service.");
        return 1;
    }
    impl = wrapWithVpp(impl);
    storeCtor(mem, impl);
    // RefBase là lớp cơ sở ảo: độ lệch nằm ở vtable[-3].
    const long off = (*reinterpret_cast<long**>(mem))[-3];
    reinterpret_cast<android::RefBase*>(mem + off)->incStrong(mem);
    if (storeRegister(mem, "default") != 0) {
        __android_log_print(6, TAG, "Cannot register Codec2's IComponentStore default service.");
        return 1;
    }
    android::hardware::joinRpcThreadpool();
}
