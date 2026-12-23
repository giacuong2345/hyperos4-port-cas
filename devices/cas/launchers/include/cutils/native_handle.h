// Phần của <cutils/native_handle.h> (AOSP) mà tiêu đề Codec2 cần; NDK không kèm tệp này.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct native_handle {
    int version;  // sizeof(native_handle_t)
    int numFds;
    int numInts;
    int data[0];
} native_handle_t;

int native_handle_delete(native_handle_t* h);

#ifdef __cplusplus
}
#endif
