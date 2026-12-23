/*
 * libhardware_legacy.so cho vendor của cas trên Android 17.
 *
 * Bản trong VNDK 30 giữ khoá chống ngủ qua HIDL android.system.suspend@1.0, dịch vụ mà
 * Android 17 đã bỏ, nên modem, âm thanh và mạng của vendor không giữ được máy thức.
 * Bản này ghi thẳng vào /sys/power/wake_lock của kernel. Vendor đã có sẵn quyền SELinux,
 * nhóm wakelock và CAP_BLOCK_SUSPEND cho việc này từ trước khi có dịch vụ HIDL.
 */
#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/queue.h>
#include <sys/socket.h>
#include <unistd.h>

#define API __attribute__((visibility("default")))
#define ERR(...) __android_log_print(ANDROID_LOG_ERROR, "cas_wakelock", __VA_ARGS__)

/* Khoá của kernel dùng chung theo tên. Hai tiến trình qcrild (hai SIM) lấy cùng một tên,
 * nên thêm phần nhận dạng dịch vụ. Dùng dòng lệnh chứ không dùng pid: nếu dịch vụ chết khi
 * đang giữ khoá, bản khởi động lại có cùng tên và nhả được khoá cũ. */
static char g_id[48];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static atomic_bool g_logged;

static int put(const char* path, const char* name) {
    char buf[192];
    int len = snprintf(buf, sizeof buf, "%s.%s", name, g_id);
    if (len < 0) return -EINVAL;
    if (len >= (int)sizeof buf) len = sizeof buf - 1;
    for (int i = 0; i < len; i++) /* kernel coi khoảng trắng là dấu ngăn thời hạn */
        if (buf[i] <= ' ') buf[i] = '_';
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    int err = 0;
    if (fd < 0 || write(fd, buf, len) != len) err = errno ? errno : EIO;
    if (fd >= 0) close(fd);
    return -err;
}

static void init_id(void) {
    char cmd[256];
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? 0 : read(fd, cmd, sizeof cmd - 1);
    if (fd >= 0) close(fd);
    if (n <= 0) {
        snprintf(g_id, sizeof g_id, "vendor");
        return;
    }
    cmd[n] = 0;
    const char* base = strrchr(cmd, '/'); /* chỉ xét argv[0] */
    size_t skip = base ? (size_t)(base + 1 - cmd) : 0;
    while (n > (ssize_t)skip && cmd[n - 1] == 0) n--;
    size_t k = 0;
    for (size_t i = skip; i < (size_t)n && k < sizeof g_id - 1; i++)
        g_id[k++] = cmd[i] > ' ' && cmd[i] != '/' ? cmd[i] : '_';
    g_id[k] = 0;
}

API int acquire_wake_lock(int lock, const char* name) {
    (void)lock;
    if (!name) return -1;
    pthread_once(&g_once, init_id);
    int r = put("/sys/power/wake_lock", name);
    if (r && !atomic_exchange(&g_logged, true)) ERR("khoá %s: %s", name, strerror(-r));
    return r ? -1 : 0;
}

API int release_wake_lock(const char* name) {
    if (!name) return -1;
    pthread_once(&g_once, init_id);
    int r = put("/sys/power/wake_unlock", name);
    /* EINVAL: khoá chưa từng được giữ, bản cũ cũng bỏ qua */
    if (r && r != -EINVAL && !atomic_exchange(&g_logged, true))
        ERR("nhả %s: %s", name, strerror(-r));
    return r && r != -EINVAL ? -1 : 0;
}

/* Phần uevent giữ đúng hành vi của bản VNDK 30; dịch vụ composer của màn hình dùng. */
struct handler {
    void (*fn)(void* data, const char* msg, int len);
    void* data;
    LIST_ENTRY(handler) list;
};
static LIST_HEAD(, handler) g_handlers = LIST_HEAD_INITIALIZER(g_handlers);
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_fd = -1;

API int uevent_init(void) {
    struct sockaddr_nl addr = {.nl_family = AF_NETLINK, .nl_pid = getpid(), .nl_groups = 0xffffffff};
    int size = 64 * 1024;
    int s = socket(PF_NETLINK, SOCK_DGRAM, NETLINK_KOBJECT_UEVENT);
    if (s < 0) return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVBUFFORCE, &size, sizeof size);
    if (bind(s, (struct sockaddr*)&addr, sizeof addr) < 0) {
        close(s);
        return 0;
    }
    g_fd = s;
    return g_fd > 0;
}

API int uevent_get_fd(void) { return g_fd; }

API int uevent_next_event(char* buffer, int length) {
    for (;;) {
        struct pollfd p = {.fd = g_fd, .events = POLLIN};
        if (poll(&p, 1, -1) <= 0 || !(p.revents & POLLIN)) continue;
        int count = recv(g_fd, buffer, length, 0);
        if (count <= 0) continue;
        struct handler* h;
        pthread_mutex_lock(&g_mutex);
        LIST_FOREACH(h, &g_handlers, list) h->fn(h->data, buffer, length);
        pthread_mutex_unlock(&g_mutex);
        return count;
    }
}

API int uevent_add_native_handler(void (*fn)(void*, const char*, int), void* data) {
    struct handler* h = malloc(sizeof *h);
    if (!h) return -1;
    h->fn = fn;
    h->data = data;
    pthread_mutex_lock(&g_mutex);
    LIST_INSERT_HEAD(&g_handlers, h, list);
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

API int uevent_remove_native_handler(void (*fn)(void*, const char*, int)) {
    int r = -1;
    struct handler* h;
    pthread_mutex_lock(&g_mutex);
    LIST_FOREACH(h, &g_handlers, list) {
        if (h->fn == fn) {
            LIST_REMOVE(h, list);
            free(h);
            r = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return r;
}
