#pragma once
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef STATE_DIR
#define STATE_DIR "/data/data/com.android.camera/cache"
#endif

// Driver GPU sập thì cả app Camera sập theo, rồi sập lại ở mọi ảnh sau. Trước khi thử thì ghi thêm
// một byte vào tệp dấu, thử xong thì xoá; tệp còn lại nghĩa là lần đó app chết giữa chừng. Một lần
// có thể chỉ vì người dùng tắt app, hai lần thì thôi dùng GPU. Không ghi được dấu cũng không dùng.
// Bước nào chuẩn bị lâu thì dễ bị tắt giữa chừng hơn, cho limit lớn hơn.
// Xoá bộ nhớ đệm của app Camera là thử lại từ đầu.
class GpuTrial {
    const char *const path;
    bool on = false;

public:
    explicit GpuTrial(const char *p, int limit = 2) : path(p) {
        const int f = ::open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (f < 0) return;
        struct stat s;
        // fsync: GPU treo có thể kéo cả máy khởi động lại
        on = !fstat(f, &s) && s.st_size < limit && write(f, "x", 1) == 1 && !fsync(f);
        close(f);
    }
    ~GpuTrial() { if (on) unlink(path); }
    GpuTrial(const GpuTrial &) = delete;
    GpuTrial &operator=(const GpuTrial &) = delete;
    explicit operator bool() const { return on; }
};
