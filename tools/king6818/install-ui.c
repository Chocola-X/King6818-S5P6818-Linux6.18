// SPDX-License-Identifier: GPL-2.0-only
/* SD installer only. Mirror the log on tty1, optionally over the boot art. */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static const unsigned char font[] = {
#include "king-font.inc"
};
_Static_assert(sizeof(font) == 4096, "expected 8x16 console font");

static int tty = -1, scale, width, height, stride;
static uint32_t *fb, *art;
static char **lines;

static void open_display(void)
{
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	int fd, bg;

	tty = open("/dev/tty1", O_RDWR | O_NOCTTY);
	if (tty < 0)
		return;
	fd = open("/dev/fb0", O_RDWR);
	bg = open("/run/king-install.bgra", O_RDONLY);
	if (fd < 0 || bg < 0 || lseek(bg, 0, SEEK_END) != 1280*720*4 ||
	    ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &f) ||
	    v.bits_per_pixel != 32 || v.red.offset != 16 || v.green.offset != 8 ||
	    v.blue.offset || v.xoffset || v.yoffset ||
	    !((v.xres == 1280 && v.yres == 720) || (v.xres == 1920 && v.yres == 1080)) ||
	    f.line_length < v.xres*4 || f.line_length > f.smem_len/v.yres)
		return;
	art = mmap(NULL, 1280*720*4, PROT_READ, MAP_PRIVATE, bg, 0);
	if (art == MAP_FAILED)
		return;
	fb = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (fb == MAP_FAILED || ioctl(tty, KDSETMODE, KD_GRAPHICS)) {
		fb = NULL;
		return;
	}
	width = v.xres;
	height = v.yres;
	stride = f.line_length / 4;
	scale = width / 640;
}

/* Text coordinates are in 640x360 units for both HDMI modes. */
#define LOG_INSET 32

static void line(int row, const char *s, uint32_t color)
{
	int x, y, i;

	if (!fb) {
		if (tty >= 0)
			dprintf(tty, "%s\r\n", s);
		return;
	}
	for (i = 0; s[i] && i < 72; i++)
		for (y = 0; y < 16*scale; y++)
			for (x = 0; x < 8*scale; x++)
				if (font[(unsigned char)s[i]*16 + y/scale] & (128 >> (x/scale)))
					fb[((LOG_INSET + row*20)*scale + y)*stride +
					   (LOG_INSET + i*8)*scale + x] = color;
}

static void render(const char *status)
{
	static int painted;
	int x, y, n = 0, row = 0;

	while (lines[n])
		n++;
	if (fb) {
		/* Within a transfer or countdown only the last line changes. */
		int start = painted ? (LOG_INSET + (n > 9 ? 9 : n)*20)*scale : 0;
		int end = painted ? start + 16*scale : height;

		for (y = start; y < end; y++) {
			const uint32_t *src = art + (y*720/height)*1280;
			for (x = 0; x < width; x++)
				fb[y*stride+x] = src[x*1280/width];
		}
		if (painted) {
			line(n > 9 ? 9 : n, status, 0xffffb9df);
			return;
		}
		painted = 1;
	} else if (tty >= 0) {
		ioctl(tty, KDSETMODE, KD_TEXT);
		dprintf(tty, "\033[2J\033[H");
	}
	for (int i = n > 9 ? n-9 : 0; i < n; i++)
		line(row++, lines[i], strstr(lines[i], "WARNING") ? 0xffffbc85 : 0xffffffff);
	line(row, status, 0xffffb9df);
}

static int countdown(void)
{
	struct pollfd key = { .fd = tty, .events = POLLIN };
	struct termios orig, raw;
	int mode, result = 1;

	if (tty < 0 || ioctl(tty, VT_ACTIVATE, 1) || ioctl(tty, VT_WAITACTIVE, 1) ||
	    tcgetattr(tty, &orig) || ioctl(tty, KDGKBMODE, &mode))
		return 1;
	raw = orig;
	cfmakeraw(&raw);
	if (tcsetattr(tty, TCSANOW, &raw))
		return 1;
	/* Medium raw also reports modifiers, function and lock keys. */
	if (!ioctl(tty, KDSKBMODE, K_MEDIUMRAW)) {
		for (int i = 10; i; i--) {
			char msg[80];
			int event;

			snprintf(msg, sizeof(msg), "Press ANY key to cancel. Erase starts in %2d s", i);
			render(msg);
			fprintf(stderr, "%s\n", msg);
			event = poll(&key, 1, 1000);
			if (event) {
				result = event > 0 && (key.revents & POLLIN) ? 2 : 1;
				break;
			}
			if (i == 1)
				result = 0;
		}
		if (ioctl(tty, KDSKBMODE, mode))
			result = 1;
	}
	if (tcsetattr(tty, TCSAFLUSH, &orig))
		result = 1;
	return result;
}

/* Forward decompressed bytes, including short writes. Never mix logs with data. */
static int transfer(const char *label, uint64_t size)
{
	static unsigned char buf[256*1024];
	uint64_t done = 0;
	int last = -1;
	ssize_t n;

	if (!size || size > (1ULL << 41))
		return 1;
	while ((n = read(0, buf, sizeof(buf))) > 0) {
		int percent;

		if (done + n > size)
			return 1;
		for (ssize_t off = 0; off < n;) {
			ssize_t written = write(1, buf+off, n-off);

			if (written <= 0)
				return 1;
			off += written;
		}
		done += n;
		percent = done*100/size;
		if (percent != last) {
			char msg[96];

			snprintf(msg, sizeof(msg), "%s  %3d%%   %llu / %llu MiB", label,
				 percent, (unsigned long long)(done >> 20),
				 (unsigned long long)(size >> 20));
			render(msg);
			if (percent % 5 == 0)
				fprintf(stderr, "%s\n", msg);
			last = percent;
		}
	}
	return n == 0 && done == size ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return 1;
	open_display();
	lines = argv + 2;
	if (!strcmp(argv[1], "wait"))
		return countdown();
	if (!strcmp(argv[1], "show")) {
		render("");
		return 0;
	}
	if (!strcmp(argv[1], "stream") && argc >= 4) {
		lines = argv + 4;
		return transfer(argv[2], strtoull(argv[3], NULL, 10));
	}
	if (!strcmp(argv[1], "text") && tty >= 0)
		return ioctl(tty, KDSETMODE, KD_TEXT) != 0;
	return 1;
}
