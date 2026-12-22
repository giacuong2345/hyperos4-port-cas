// Bản 64-bit của /vendor/bin/hw/android.hardware.audio.service.
// HyperOS 4 không còn chạy được chương trình 32-bit. Mọi thư viện HAL âm thanh
// đều có sẵn bản 64-bit trong vendor của cas; ở đây chỉ viết lại phần khởi chạy,
// đăng ký đúng các giao diện mà bản 32-bit gốc đăng ký.
#include <signal.h>
#include <string>
#include <initializer_list>

extern "C" int property_get_int32(const char*, int);
// libc++ của VNDK 30 chưa có hàm này
#include <cstdlib>
namespace std { inline namespace __1 {
void __libcpp_verbose_abort(const char*, ...) { abort(); }
} }

extern "C" int __android_log_print(int, const char*, const char*, ...);

namespace android {
namespace hardware {
void configureRpcThreadpool(size_t, bool);
void joinRpcThreadpool();
int registerPassthroughServiceImplementation(const std::string&, const std::string&,
                                             const std::string&);
}  // namespace hardware
}  // namespace android

// ProcessState trả về sp<> qua con trỏ ẩn; khai báo bằng tên đã mã hoá để
// không phải kéo cả header của AOSP vào.
struct Sp { void* p; ~Sp() {} };
extern "C" Sp binderInit(const char*) __asm__("_ZN7android12ProcessState14initWithDriverEPKc");
extern "C" void binderStart(void*) __asm__("_ZN7android12ProcessState15startThreadPoolEv");
extern "C" Sp hwInit(size_t) __asm__("_ZN7android8hardware12ProcessState16initWithMmapSizeEm");

#define TAG "audiohalservice"
using List = std::initializer_list<const char*>;

static bool registerFirst(List names) {
    for (const char* n : names)
        if (android::hardware::registerPassthroughServiceImplementation(n, n, "default") == 0)
            return true;
    return false;
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    Sp vnd = binderInit("/dev/vndbinder");
    binderStart(vnd.p);

    int kb = property_get_int32("persist.vendor.audio.service.hwbinder.size_kbyte", -1);
    if (kb < 0) kb = property_get_int32("persist.vendor.audio.hw.binder.size_kbyte", 1024);
    if (kb > 0) hwInit(size_t(kb) * 1024);
    android::hardware::configureRpcThreadpool(16, true);

    struct { const char* what; List names; bool required; } apis[] = {
        {"Audio Core API", {"android.hardware.audio@6.0::IDevicesFactory",
                            "android.hardware.audio@5.0::IDevicesFactory",
                            "android.hardware.audio@4.0::IDevicesFactory",
                            "android.hardware.audio@2.0::IDevicesFactory"}, true},
        {"Audio Effect API", {"android.hardware.audio.effect@6.0::IEffectsFactory",
                              "android.hardware.audio.effect@5.0::IEffectsFactory",
                              "android.hardware.audio.effect@4.0::IEffectsFactory",
                              "android.hardware.audio.effect@2.0::IEffectsFactory"}, true},
        {"Soundtrigger API", {"android.hardware.soundtrigger@2.3::ISoundTriggerHw",
                              "android.hardware.soundtrigger@2.2::ISoundTriggerHw",
                              "android.hardware.soundtrigger@2.1::ISoundTriggerHw",
                              "android.hardware.soundtrigger@2.0::ISoundTriggerHw"}, false},
        {"Bluetooth Audio API",
         {"android.hardware.bluetooth.audio@2.0::IBluetoothAudioProvidersFactory"}, false},
        {"Bluetooth Audio Offload API",
         {"android.hardware.bluetooth.a2dp@1.0::IBluetoothAudioOffload"}, false},
        {"QTI Bluetooth Audio", {"com.qualcomm.qti.bluetooth_audio@1.0::IBluetoothAudio"}, false},
    };
    for (auto& a : apis) {
        if (registerFirst(a.names)) continue;
        __android_log_print(a.required ? 6 : 5, TAG, "Could not register %s", a.what);
        if (a.required) return 1;
    }
    android::hardware::joinRpcThreadpool();
}
