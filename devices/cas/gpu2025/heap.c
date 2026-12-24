// libdmabufcas1.so: bốn hàm của libdmabufheap mà driver 2025 gọi, chạy trên ION của kernel 4.19.
// Bản gốc chỉ biết /dev/dma_heap, kernel này không có các heap đó.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define API __attribute__((visibility("default")))

struct ion_allocation_data { uint64_t len; uint32_t heap_id_mask, flags, fd, unused; };
struct ion_heap_data { char name[32]; uint32_t type, heap_id, reserved0, reserved1, reserved2; };
struct ion_heap_query { uint32_t cnt, reserved0; uint64_t heaps; uint32_t reserved1, reserved2; };
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_HEAP_QUERY _IOWR('I', 8, struct ion_heap_query)

#define HEAPS 16
struct map { char name[48]; unsigned mask, flags; };
typedef struct BufferAllocator { int ion, n; pthread_mutex_t lock; struct map m[HEAPS]; } BufferAllocator;

static unsigned byName(int ion, const char *name) {
    struct ion_heap_data heap[32];
    struct ion_heap_query q = {.cnt = 32, .heaps = (uintptr_t)heap};
    memset(heap, 0, sizeof heap);
    if (ioctl(ion, ION_IOC_HEAP_QUERY, &q) < 0) return 0;
    for (unsigned i = 0; i < q.cnt && i < 32; i++)
        if (!strncmp(heap[i].name, name, sizeof heap[i].name) && heap[i].heap_id < 32) return 1u << heap[i].heap_id;
    return 0;
}

static struct map *find(BufferAllocator *a, const char *name) {
    for (int i = 0; i < a->n; i++)
        if (!strcmp(a->m[i].name, name)) return &a->m[i];
    return NULL;
}

API BufferAllocator *CreateDmabufHeapBufferAllocator(void) {
    BufferAllocator *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    pthread_mutex_init(&a->lock, NULL);
    a->ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
    return a;
}

API void FreeDmabufHeapBufferAllocator(BufferAllocator *a) {
    if (!a) return;
    if (a->ion >= 0) close(a->ion);
    pthread_mutex_destroy(&a->lock);
    free(a);
}

// ionName rỗng: dùng mask/flags kiểu cũ do driver đưa; có tên thì hỏi kernel số của heap đó.
API int MapDmabufHeapNameToIonHeap(BufferAllocator *a, const char *name, const char *ionName, unsigned ionFlags,
                                   unsigned legacyMask, unsigned legacyFlags) {
    if (!a || !name || strlen(name) >= sizeof a->m->name) return -EINVAL;
    unsigned mask = legacyMask, flags = legacyFlags;
    if (!mask && ionName && *ionName && a->ion >= 0) mask = byName(a->ion, ionName), flags = ionFlags;
    if (!mask) return -EINVAL;
    pthread_mutex_lock(&a->lock);
    struct map *m = find(a, name);
    if (!m && a->n < HEAPS) m = &a->m[a->n++];
    if (m) {
        strcpy(m->name, name);
        m->mask = mask;
        m->flags = flags;
    }
    pthread_mutex_unlock(&a->lock);
    return m ? 0 : -ENOMEM;
}

API int DmabufHeapAlloc(BufferAllocator *a, const char *name, size_t len, unsigned heapFlags, size_t align) {
    (void)heapFlags;
    (void)align;
    if (!a || !name) return -EINVAL;
    if (a->ion < 0) return -ENODEV;
    struct ion_allocation_data d = {.len = len};
    pthread_mutex_lock(&a->lock);
    struct map *m = find(a, name);
    if (m) d.heap_id_mask = m->mask, d.flags = m->flags;
    pthread_mutex_unlock(&a->lock);
    if (!m) d.heap_id_mask = byName(a->ion, strncmp(name, "qcom,", 5) ? name : name + 5);
    if (!d.heap_id_mask) return -EINVAL;
    int rc;
    do rc = ioctl(a->ion, ION_IOC_ALLOC, &d);
    while (rc < 0 && errno == EINTR);
    return rc < 0 ? -errno : (int)d.fd;
}
