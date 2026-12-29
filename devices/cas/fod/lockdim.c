/*
 * Độ sáng ở màn hình khoá.
 *
 * Khi màn hình khoá hiện, HyperOS bật chế độ siêu sáng của tấm nền để cảm biến vân tay đọc được, rồi phủ
 * một lớp đen lên cho mắt vẫn thấy đúng độ sáng đang đặt. SurfaceFlinger lấy độ sáng đó từ
 * /dev/mi_display/disp_feature, kernel 4.19 không có, nên lớp đen luôn ở một mức và thanh kéo không tác dụng.
 * Hai hàm này thay cho readyToRun và threadLoop của FodMonitorThread trong libmisurfaceflinger.so: đọc
 * độ sáng từ sysfs và chờ kernel báo (sysfs_notify) mỗi khi nó đổi.
 *
 * Chỉ dùng hàm thư viện đã có trong bảng PLT, không có biến toàn cục ghi được. scripts/legacy_vendor.py nối.
 */
typedef unsigned char u8;
struct pollfd { int fd; short events, revents; };

int __open_2(const char *, int);
long pread(int, void *, unsigned long, long);
int poll(struct pollfd *, unsigned long, int);
int usleep(unsigned);
int pthread_mutex_lock(void *);
int pthread_mutex_unlock(void *);
void _ZN7android20MiSurfaceFlingerImpl27updateHBMOverlayAlphaLockedEi(void *, int);

#define FD(t)     (*(int *)((u8 *)(t) + 0x8c))
#define IMPL(t)   (*(u8 **)((u8 *)(t) + 0xa0))
#define LEVEL(t)  (*(int *)((u8 *)(t) + 0xb8))
#define FLINGER(m) (*(u8 **)((m) + 0x580))
#define DISPLAY(f) (*(void *volatile *)((f) + 0x1260))

/*
 * SurfaceFlinger tính độ đục = 1 - (x / 3361)^0,455. Bảng này đổi độ sáng của tấm nền ra x sao cho độ đục
 * trùng với mi,mdss-dsi-dimlayer-brightness-alpha-lut của tấm nền J1S.
 */
static const struct { unsigned short level, x; } table[] = {
	{0, 1}, {4, 12}, {8, 14}, {12, 15}, {13, 17}, {20, 22}, {24, 26}, {30, 33}, {68, 82}, {133, 156},
	{218, 256}, {328, 384}, {486, 540}, {642, 726}, {832, 943}, {1043, 1190}, {1267, 1469}, {1500, 1781},
	{1770, 2125}, {2000, 2405}, {2047, 2479},
};

static __attribute__((noinline)) int current(int fd)
{
	char s[16];
	long n = pread(fd, s, sizeof(s), 0);
	int v = 0;
	unsigned i;

	if (n <= 0)
		return -1;
	for (i = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++)
		v = v * 10 + s[i] - '0';
	if (!v)         /* màn hình tắt: 0 nghĩa là chưa có số, SurfaceFlinger giữ mức cũ */
		return 0;
	for (i = 1; i < sizeof(table) / sizeof(*table); i++)
		if (v <= table[i].level)
			return table[i - 1].x + (table[i].x - table[i - 1].x) *
				(v - table[i - 1].level) / (table[i].level - table[i - 1].level);
	return table[i - 1].x;
}

static __attribute__((noinline)) void apply(void *t, int x)
{
	u8 *impl = IMPL(t), *flinger = FLINGER(impl), *lock = flinger + 0x120;

	if (!DISPLAY(flinger))  /* đang khởi động, chưa có màn hình: để lần báo sau */
		return;
	LEVEL(t) = x;
	pthread_mutex_lock(lock);
	_ZN7android20MiSurfaceFlingerImpl27updateHBMOverlayAlphaLockedEi(impl, x);
	pthread_mutex_unlock(lock);
}

__attribute__((section(".text.ready"))) int ready(void *t)
{
	int x, fd = __open_2("/sys/class/backlight/panel0-backlight/brightness", 02000000 /* O_RDONLY | O_CLOEXEC */);

	FD(t) = fd;
	LEVEL(t) = 0;
	if (fd < 0)
		return -1;
	x = current(fd);
	if (x > 0)
		apply(t, x);
	return 0;
}

__attribute__((section(".text.loop"))) int loop(void *t)
{
	struct pollfd p = { FD(t), 0x2 /* POLLPRI */, 0 };
	int x;

	if (poll(&p, 1, -1) < 0) {
		usleep(100000);
		return 1;
	}
	x = current(p.fd);
	if (x < 0)
		return 0;       /* mất nút sysfs: dừng luồng, như khi không có disp_feature */
	if (x != LEVEL(t))
		apply(t, x);
	usleep(16000);          /* độ sáng đổi dần hàng trăm nấc một giây, một lần mỗi khung hình là đủ */
	return 1;
}
