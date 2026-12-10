/*
 * lizard-cam: capture from the V853 CSI (/dev/video0).
 *
 * Two paths:
 *  - raw Bayer (default): software 2x2-binning debayer on the CPU;
 *  - ISP (-y WxH): the hardware ISP delivers NV12 at WxH (scaled by the
 *    VIPP); this program only runs the 3A loop: auto exposure through the
 *    sensor controls and grey-world white balance through the ISP's
 *    red/blue balance controls.
 *
 *   lizard-cam [-d /dev/video0] [-n frames] [-e exposure] [-g gain]
 *              [-a] [-o out.nv12|-] [-p thumb.ppm] [-s scale] [-r raw.bin]
 *              [-y WxH] [-w]
 *
 *   -y   use the ISP, NV12 output of WxH (e.g. 1920x1080, 960x540)
 *   -w   (ISP) auto white balance
 *   -o   write NV12 per frame (raw path: at half resolution, 960x540 for
 *        1080p; ISP path: at WxH); "-" = stdout, e.g.
 *        | cedar-venc -i - -W 960 -H 540 -o x.h264
 *   -p   write the last frame as a PPM, downscaled by -s (default 4)
 *   -r   write the last raw frame (16-bit LE samples) as-is
 *   -a   simple auto exposure/gain on the green channel
 *   -k   sensor black level in 10-bit units (default 64), subtracted first
 *   -u   use the default uncached (coherent) buffers instead of cached ones
 *   -e/-g  fixed V4L2 exposure (lines) / analogue gain (64 = 1x)
 *
 * Per-frame statistics go to stderr.
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <linux/videodev2.h>

#define NBUF 4

struct buf {
	void *p;
	size_t len;
};

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static int set_ctrl(int fd, unsigned int id, int val)
{
	struct v4l2_control c = { .id = id, .value = val };

	return xioctl(fd, VIDIOC_S_CTRL, &c);
}

static int get_ctrl(int fd, unsigned int id, int *val)
{
	struct v4l2_control c = { .id = id };

	if (xioctl(fd, VIDIOC_G_CTRL, &c) < 0)
		return -1;
	*val = c.value;
	return 0;
}

static int query_range(int fd, unsigned int id, int *min, int *max)
{
	struct v4l2_queryctrl q = { .id = id };

	if (xioctl(fd, VIDIOC_QUERYCTRL, &q) < 0)
		return -1;
	*min = q.minimum;
	*max = q.maximum;
	return 0;
}

/* Bayer cell offsets: which of the 2x2 positions is R and B */
static void bayer_pos(uint32_t fourcc, int *rx, int *ry, int *bx, int *by)
{
	switch (fourcc) {
	case V4L2_PIX_FMT_SGRBG10: *rx = 1; *ry = 0; *bx = 0; *by = 1; break;
	case V4L2_PIX_FMT_SGBRG10: *rx = 0; *ry = 1; *bx = 1; *by = 0; break;
	case V4L2_PIX_FMT_SBGGR10: *rx = 1; *ry = 1; *bx = 0; *by = 0; break;
	default:                   *rx = 0; *ry = 0; *bx = 1; *by = 1; break;
	}
}

static inline uint8_t clip8(int v)
{
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* 10-bit linear -> 8-bit with a gamma-ish curve (sqrt) */
static uint8_t lut[1024];
/* raw 10-bit -> black-level-subtracted, rescaled to 0..1023 */
static uint16_t blc[1024];

static void init_lut(int black)
{
	int i;

	for (i = 0; i < 1024; i++)
		blc[i] = i <= black ? 0 : (i - black) * 1023 / (1023 - black);

	for (i = 0; i < 1024; i++) {
		double x = i / 1023.0;
		double y = x < 0.0031308 ? 12.92 * x : 1.055 * pow(x, 1 / 2.4) - 0.055;

		lut[i] = clip8((int)(y * 255 + 0.5));
	}
}

struct stats {
	unsigned long sum[3];
	unsigned long n;
	unsigned int max;
};

/*
 * 2x2 binning: each Bayer quad becomes one RGB pixel; written as NV12
 * (w/2 x h/2) and/or into rgb (for the thumbnail). wb: R/B gains in 1/256.
 */
static void debayer_bin(const uint16_t *raw, int w, int h, int stride16,
			uint32_t fourcc, int wbr, int wbb, uint8_t *nv12,
			struct stats *st)
{
	int rx, ry, bx, by, x, y, ow = w / 2, oh = h / 2;
	uint8_t *Y = nv12, *UV = nv12 ? nv12 + ow * oh : NULL;

	bayer_pos(fourcc, &rx, &ry, &bx, &by);
	memset(st, 0, sizeof(*st));

	for (y = 0; y < oh; y++) {
		const uint16_t *l0 = raw + (2 * y) * stride16;
		const uint16_t *l1 = l0 + stride16;
		const uint16_t *lr = ry ? l1 : l0, *lb = by ? l1 : l0;
		/* greens: (row ry, col 1-rx) and (row 1-ry, col rx) */
		const uint16_t *lg0 = ry ? l1 : l0;
		const uint16_t *lg1 = ry ? l0 : l1;

		for (x = 0; x < ow; x++) {
			unsigned int r = blc[lr[2 * x + rx] & 0x3ff];
			unsigned int b = blc[lb[2 * x + bx] & 0x3ff];
			unsigned int g = blc[((lg0[2 * x + (1 - rx)] & 0x3ff) +
					      (lg1[2 * x + rx] & 0x3ff)) >> 1];
			int R, G, B;

			st->sum[0] += r;
			st->sum[1] += g;
			st->sum[2] += b;
			if (g > st->max)
				st->max = g;

			if (!nv12)
				continue;
			r = (r * wbr) >> 8;
			b = (b * wbb) >> 8;
			R = lut[r > 1023 ? 1023 : r];
			G = lut[g];
			B = lut[b > 1023 ? 1023 : b];
			Y[y * ow + x] = clip8((66 * R + 129 * G + 25 * B + 128) / 256 + 16);
			if (!(y & 1) && !(x & 1)) {
				UV[(y / 2) * ow + x] =
					clip8((-38 * R - 74 * G + 112 * B + 128) / 256 + 128);
				UV[(y / 2) * ow + x + 1] =
					clip8((112 * R - 94 * G - 18 * B + 128) / 256 + 128);
			}
		}
	}
	st->n = (unsigned long)ow * oh;
}

static void write_ppm(const char *path, const uint16_t *raw, int w, int h,
		      int stride16, uint32_t fourcc, int scale, int wbr, int wbb)
{
	int rx, ry, bx, by, x, y, ow = w / scale, oh = h / scale;
	FILE *f = fopen(path, "wb");

	if (!f) {
		perror(path);
		return;
	}
	bayer_pos(fourcc, &rx, &ry, &bx, &by);
	fprintf(f, "P6\n%d %d\n255\n", ow, oh);
	for (y = 0; y < oh; y++) {
		/* top-left quad of each scale x scale block */
		int sy = (y * scale) & ~1;
		const uint16_t *l0 = raw + sy * stride16, *l1 = l0 + stride16;

		for (x = 0; x < ow; x++) {
			int sx = (x * scale) & ~1;
			unsigned int r = blc[(ry ? l1 : l0)[sx + rx] & 0x3ff];
			unsigned int b = blc[(by ? l1 : l0)[sx + bx] & 0x3ff];
			unsigned int g = blc[(((ry ? l1 : l0)[sx + 1 - rx] & 0x3ff) +
					      ((ry ? l0 : l1)[sx + rx] & 0x3ff)) >> 1];
			uint8_t px[3];

			r = (r * wbr) >> 8;
			b = (b * wbb) >> 8;
			px[0] = lut[r > 1023 ? 1023 : r];
			px[1] = lut[g];
			px[2] = lut[b > 1023 ? 1023 : b];
			fwrite(px, 1, 3, f);
		}
	}
	fclose(f);
	fprintf(stderr, "wrote %s (%dx%d)\n", path, ow, oh);
}

/* ISP path: statistics on a subsampled NV12 frame */
struct ystats {
	double y, u, v;
	unsigned int ymax;
};

static void nv12_stats(const uint8_t *p, int w, int h, int stride,
		       struct ystats *st)
{
	const uint8_t *uv = p + (size_t)stride * h;
	unsigned long sy = 0, su = 0, sv = 0, n = 0, nc = 0;
	int x, y;

	st->ymax = 0;
	for (y = 0; y < h; y += 8)
		for (x = 0; x < w; x += 8) {
			unsigned int v = p[(size_t)y * stride + x];

			sy += v;
			if (v > st->ymax)
				st->ymax = v;
			n++;
		}
	for (y = 0; y < h / 2; y += 4)
		for (x = 0; x < w; x += 8) {
			su += uv[(size_t)y * stride + x];
			sv += uv[(size_t)y * stride + x + 1];
			nc++;
		}
	st->y = (double)sy / n;
	st->u = (double)su / nc;
	st->v = (double)sv / nc;
}

static void nv12_ppm(const char *path, const uint8_t *p, int w, int h,
		     int stride, int scale)
{
	const uint8_t *uv = p + (size_t)stride * h;
	int x, y, ow = w / scale, oh = h / scale;
	FILE *f = fopen(path, "wb");

	if (!f) {
		perror(path);
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", ow, oh);
	for (y = 0; y < oh; y++)
		for (x = 0; x < ow; x++) {
			int sx = x * scale, sy = y * scale;
			/* full range BT.601 */
			int Y = p[(size_t)sy * stride + sx];
			int U = uv[(size_t)(sy / 2) * stride + (sx & ~1)] - 128;
			int V = uv[(size_t)(sy / 2) * stride + (sx & ~1) + 1] - 128;
			uint8_t px[3] = {
				clip8(Y + (359 * V >> 8)),
				clip8(Y - ((88 * U + 183 * V) >> 8)),
				clip8(Y + (454 * U >> 8)),
			};

			fwrite(px, 1, 3, f);
		}
	fclose(f);
	fprintf(stderr, "wrote %s (%dx%d)\n", path, ow, oh);
}

static void set_exposure(int fd, double k, int *exposure, int *gain,
			 int emin, int emax, int gmin, int gmax)
{
	long tot = (long)*exposure * *gain;

	if (k > 2)
		k = 2;
	if (k < 0.5)
		k = 0.5;
	tot = (long)(tot * k);
	/* exposure first, then analogue gain */
	*exposure = tot / gmin;
	if (*exposure > emax)
		*exposure = emax;
	if (*exposure < emin)
		*exposure = emin;
	*gain = tot / *exposure;
	if (*gain > gmax)
		*gain = gmax;
	if (*gain < gmin)
		*gain = gmin;
	set_ctrl(fd, V4L2_CID_EXPOSURE, *exposure);
	set_ctrl(fd, V4L2_CID_ANALOGUE_GAIN, *gain);
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/video0", *out = NULL, *ppm = NULL, *rawout = NULL;
	int frames = 30, exposure = -1, gain = -1, ae = 0, scale = 4, opt;
	int fd, i, w, h, stride16, emin = 1, emax = 1000, gmin = 64, gmax = 4096;
	struct v4l2_format fmt;
	struct v4l2_requestbuffers rb;
	struct buf bufs[NBUF];
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	uint8_t *nv12 = NULL;
	FILE *fo = NULL;
	double t0;
	int wbr = 256, wbb = 256, black = 64, uncached = 0;
	int isp = 0, yw = 0, yh = 0, awb = 0, rgain = 256, bgain = 256;
	double tp, tproc = 0;

	while ((opt = getopt(argc, argv, "d:n:e:g:ao:p:s:r:k:uy:w")) != -1) {
		switch (opt) {
		case 'd': dev = optarg; break;
		case 'n': frames = atoi(optarg); break;
		case 'e': exposure = atoi(optarg); break;
		case 'g': gain = atoi(optarg); break;
		case 'a': ae = 1; break;
		case 'k': black = atoi(optarg); break;
		case 'u': uncached = 1; break;
		case 'o': out = optarg; break;
		case 'p': ppm = optarg; break;
		case 's': scale = atoi(optarg) & ~1; break;
		case 'r': rawout = optarg; break;
		case 'y':
			if (sscanf(optarg, "%dx%d", &yw, &yh) != 2) {
				fprintf(stderr, "-y WxH\n");
				return 2;
			}
			isp = 1;
			break;
		case 'w': awb = 1; break;
		default:
			fprintf(stderr, "see source header for usage\n");
			return 2;
		}
	}
	if (scale < 2)
		scale = 2;
	init_lut(black);

	fd = open(dev, O_RDWR);
	if (fd < 0) {
		perror(dev);
		return 1;
	}

	memset(&fmt, 0, sizeof(fmt));
	fmt.type = type;
	if (xioctl(fd, VIDIOC_G_FMT, &fmt) < 0) {
		perror("G_FMT");
		return 1;
	}
	if (isp) {
		fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
		fmt.fmt.pix.width = yw;
		fmt.fmt.pix.height = yh;
		if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
			perror("S_FMT NV12");
			return 1;
		}
		if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_NV12) {
			fprintf(stderr, "no ISP (NV12) support on %s\n", dev);
			return 1;
		}
	} else if (fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_NV12) {
		/* back to the sensor's raw format */
		fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_SRGGB10;
		fmt.fmt.pix.width = 1920;
		fmt.fmt.pix.height = 1080;
		if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
			perror("S_FMT raw");
			return 1;
		}
	}
	w = fmt.fmt.pix.width;
	h = fmt.fmt.pix.height;
	stride16 = fmt.fmt.pix.bytesperline / 2;
	fprintf(stderr, "%s: %dx%d %.4s, %u bytes/line\n", dev, w, h,
		(char *)&fmt.fmt.pix.pixelformat, fmt.fmt.pix.bytesperline);

	query_range(fd, V4L2_CID_EXPOSURE, &emin, &emax);
	query_range(fd, V4L2_CID_ANALOGUE_GAIN, &gmin, &gmax);
	if (exposure >= 0 && set_ctrl(fd, V4L2_CID_EXPOSURE, exposure) < 0)
		perror("exposure");
	if (gain >= 0 && set_ctrl(fd, V4L2_CID_ANALOGUE_GAIN, gain) < 0)
		perror("gain");
	if (get_ctrl(fd, V4L2_CID_EXPOSURE, &exposure) < 0)
		exposure = emax;
	if (get_ctrl(fd, V4L2_CID_ANALOGUE_GAIN, &gain) < 0)
		gain = gmin;

	memset(&rb, 0, sizeof(rb));
	rb.count = NBUF;
	rb.type = type;
	rb.memory = V4L2_MEMORY_MMAP;
	/*
	 * Coherent buffers are mapped uncached on ARMv7 and CPU reads from
	 * them are very slow; ask for cached ones (vb2 syncs on DQBUF).
	 */
	if (!uncached)
		rb.flags = V4L2_MEMORY_FLAG_NON_COHERENT;
	if (xioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) {
		perror("REQBUFS");
		return 1;
	}
	fprintf(stderr, "%u buffers, %s\n", rb.count,
		!uncached && (rb.capabilities & V4L2_BUF_CAP_SUPPORTS_MMAP_CACHE_HINTS) &&
		(rb.flags & V4L2_MEMORY_FLAG_NON_COHERENT) ? "cached" : "uncached");
	for (i = 0; i < (int)rb.count; i++) {
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP,
					 .index = i };

		if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0) {
			perror("QUERYBUF");
			return 1;
		}
		bufs[i].len = b.length;
		bufs[i].p = mmap(NULL, b.length, PROT_READ | PROT_WRITE,
				 MAP_SHARED, fd, b.m.offset);
		if (bufs[i].p == MAP_FAILED) {
			perror("mmap");
			return 1;
		}
		if (xioctl(fd, VIDIOC_QBUF, &b) < 0) {
			perror("QBUF");
			return 1;
		}
	}

	if (out && !isp) {
		nv12 = malloc((size_t)(w / 2) * (h / 2) * 3 / 2);
		fo = strcmp(out, "-") ? fopen(out, "wb") : stdout;
		if (!nv12 || !fo) {
			perror(out);
			return 1;
		}
	} else if (out) {
		fo = strcmp(out, "-") ? fopen(out, "wb") : stdout;
		if (!fo) {
			perror(out);
			return 1;
		}
	}

	if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
		perror("STREAMON");
		return 1;
	}
	t0 = now();

	for (i = 0; i < frames; i++) {
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP };
		struct stats st;
		double mr, mg, mb;
		fd_set fds;
		struct timeval tv = { .tv_sec = 2 };

		FD_ZERO(&fds);
		FD_SET(fd, &fds);
		if (select(fd + 1, &fds, NULL, NULL, &tv) <= 0) {
			fprintf(stderr, "frame %d: timeout (no frame from CSI)\n", i);
			break;
		}
		if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) {
			perror("DQBUF");
			break;
		}

		if (isp) {
			const uint8_t *p = bufs[b.index].p;
			int bpl = fmt.fmt.pix.bytesperline;
			struct ystats ys;

			tp = now();
			nv12_stats(p, w, h, bpl, &ys);
			tproc += now() - tp;
			get_ctrl(fd, V4L2_CID_RED_BALANCE, &rgain);
			get_ctrl(fd, V4L2_CID_BLUE_BALANCE, &bgain);
			fprintf(stderr, "frame %3d seq %u: Y %.0f (max %u) U %.1f V %.1f  exp %d gain %d  wb R %d B %d\n",
				i, b.sequence, ys.y, ys.ymax, ys.u, ys.v, exposure,
				gain, rgain, bgain);
			if (fo)
				fwrite(p, 1, (size_t)bpl * h * 3 / 2, fo);
			if (i == frames - 1 && ppm)
				nv12_ppm(ppm, p, w, h, bpl, scale);
			if (ae && ys.y > 0)
				/* output is gamma encoded: ~linear^(1/2.2) */
				set_exposure(fd, pow(110.0 / ys.y, 1.5), &exposure,
					     &gain, emin, emax, gmin, gmax);
			if (awb) {
				/* grey world on approximate RGB means */
				double R = ys.y + 1.402 * (ys.v - 128);
				double G = ys.y - 0.344 * (ys.u - 128) -
					   0.714 * (ys.v - 128);
				double B = ys.y + 1.772 * (ys.u - 128);

				if (R > 8 && B > 8 && G > 8) {
					rgain = (int)(rgain * pow(G / R, 0.7));
					bgain = (int)(bgain * pow(G / B, 0.7));
					rgain = rgain < 64 ? 64 : rgain > 4095 ? 4095 : rgain;
					bgain = bgain < 64 ? 64 : bgain > 4095 ? 4095 : bgain;
					set_ctrl(fd, V4L2_CID_RED_BALANCE, rgain);
					set_ctrl(fd, V4L2_CID_BLUE_BALANCE, bgain);
				}
			}
			if (xioctl(fd, VIDIOC_QBUF, &b) < 0) {
				perror("QBUF");
				break;
			}
			continue;
		}

		tp = now();
		debayer_bin(bufs[b.index].p, w, h, stride16,
			    fmt.fmt.pix.pixelformat, wbr, wbb, nv12, &st);
		tproc += now() - tp;
		mr = (double)st.sum[0] / st.n;
		mg = (double)st.sum[1] / st.n;
		mb = (double)st.sum[2] / st.n;
		/* grey-world white balance, smoothed */
		if (mr > 4 && mb > 4) {
			wbr = (wbr * 3 + (int)(256 * mg / mr)) / 4;
			wbb = (wbb * 3 + (int)(256 * mg / mb)) / 4;
		}
		fprintf(stderr, "frame %3d seq %u: mean R %.0f G %.0f B %.0f max %u  exp %d gain %d\n",
			i, b.sequence, mr, mg, mb, st.max, exposure, gain);

		if (fo)
			fwrite(nv12, 1, (size_t)(w / 2) * (h / 2) * 3 / 2, fo);
		if (i == frames - 1 && ppm)
			write_ppm(ppm, bufs[b.index].p, w, h, stride16,
				  fmt.fmt.pix.pixelformat, scale, wbr, wbb);
		if (i == frames - 1 && rawout) {
			FILE *f = fopen(rawout, "wb");

			if (f) {
				fwrite(bufs[b.index].p, 1, b.bytesused, f);
				fclose(f);
			}
		}

		if (ae && mg > 0)
			/* target ~20% of full scale on green */
			set_exposure(fd, 200.0 / mg, &exposure, &gain, emin,
				     emax, gmin, gmax);

		if (xioctl(fd, VIDIOC_QBUF, &b) < 0) {
			perror("QBUF");
			break;
		}
	}

	if (i)
		fprintf(stderr, "%d frames in %.2f s (%.1f fps)\n", i, now() - t0,
			i / (now() - t0));
	if (i)
		fprintf(stderr, "processing: %.1f ms/frame\n", tproc * 1000 / i);
	xioctl(fd, VIDIOC_STREAMOFF, &type);
	if (fo && fo != stdout)
		fclose(fo);
	close(fd);
	return i == frames ? 0 : 1;
}
