/*
 * cedar-venc: minimal hardware H.264 / JPEG encoder test for the V853 VE
 * (vendor libvencoder over /dev/cedar_dev).
 *
 *   cedar-venc [-c h264|jpeg] [-W w] [-H h] [-n frames] [-r fps]
 *              [-b bitrate] [-q jpeg_quality] [-i in.nv12] -o out
 *
 * Input is raw NV12 (w*h luma + w*h/2 interleaved CbCr per frame), "-"
 * for stdin; without -i a moving test pattern is generated. For JPEG each
 * frame is written as out (n=1) or out.%03d.
 */
#include <errno.h>
#include <getopt.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#include "vencoder.h"
#include "memoryAdapter.h"

#define NUM_INBUF 2

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static VencInputBuffer inbuf[NUM_INBUF];
static int inbuf_free[NUM_INBUF];

static int input_done(VideoEncoder *enc, void *app,
		      VencCbInputBufferDoneInfo *info)
{
	int i;

	(void)enc; (void)app;
	pthread_mutex_lock(&lock);
	for (i = 0; i < NUM_INBUF; i++) {
		if (inbuf[i].pAddrVirY == info->pInputBuffer->pAddrVirY) {
			inbuf_free[i] = 1;
			break;
		}
	}
	pthread_cond_broadcast(&cond);
	pthread_mutex_unlock(&lock);
	return 0;
}

static int event_handler(VideoEncoder *enc, void *app, VencEventType ev,
			 unsigned int d1, unsigned int d2, void *data)
{
	(void)enc; (void)app; (void)ev; (void)d1; (void)d2; (void)data;
	return 0;
}

static int get_free_inbuf(void)
{
	int i, r = -1;

	pthread_mutex_lock(&lock);
	while (r < 0) {
		for (i = 0; i < NUM_INBUF; i++)
			if (inbuf_free[i]) {
				inbuf_free[i] = 0;
				r = i;
				break;
			}
		if (r < 0)
			pthread_cond_wait(&cond, &lock);
	}
	pthread_mutex_unlock(&lock);
	return r;
}

static void pattern(unsigned char *y, unsigned char *c, int w, int h, int n)
{
	int i, j;

	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			y[j * w + i] = (unsigned char)(((i + 4 * n) ^ j) & 0xff);
	for (j = 0; j < h / 2; j++)
		for (i = 0; i < w / 2; i++) {
			c[j * w + 2 * i] = (unsigned char)(128 + 100 * (i * 2 < w / 2 ? -1 : 1) * ((j + n) % 64 < 32));
			c[j * w + 2 * i + 1] = (unsigned char)(i * 255 / (w / 2));
		}
}

static long long now_us(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return tv.tv_sec * 1000000LL + tv.tv_usec;
}

static void usage(void)
{
	fprintf(stderr, "usage: cedar-venc [-c h264|jpeg] [-W w] [-H h] [-n frames] "
		"[-r fps] [-b bitrate] [-q quality] [-i in.nv12|-] -o out\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *codec = "h264", *in = NULL, *out = NULL;
	int w = 1280, h = 720, frames = 60, fps = 30, quality = 90;
	int bitrate = 4 * 1024 * 1024, opt, i, ret = 1, encoded = 0;
	unsigned int vbv = 4 * 1024 * 1024;
	VENC_CODEC_TYPE type;
	struct ScMemOpsS *memops;
	VideoEncoder *enc;
	VencBaseConfig base;
	VencAllocateBufferParam bp;
	VencCbType cb;
	FILE *fin = NULL, *fout = NULL;
	long long t0;

	while ((opt = getopt(argc, argv, "c:W:H:n:r:b:q:i:o:")) != -1) {
		switch (opt) {
		case 'c': codec = optarg; break;
		case 'W': w = atoi(optarg); break;
		case 'H': h = atoi(optarg); break;
		case 'n': frames = atoi(optarg); break;
		case 'r': fps = atoi(optarg); break;
		case 'b': bitrate = atoi(optarg); break;
		case 'q': quality = atoi(optarg); break;
		case 'i': in = optarg; break;
		case 'o': out = optarg; break;
		default: usage();
		}
	}
	if (!out || w <= 0 || h <= 0 || (w & 15) || (h & 7))
		usage();

	if (!strcmp(codec, "h264"))
		type = VENC_CODEC_H264;
	else if (!strcmp(codec, "jpeg"))
		type = VENC_CODEC_JPEG;
	else
		usage();

	if (in) {
		fin = strcmp(in, "-") ? fopen(in, "rb") : stdin;
		if (!fin) {
			perror(in);
			return 1;
		}
	}

	memops = MemAdapterGetOpsS();
	if (!memops || CdcMemOpen(memops) < 0) {
		fprintf(stderr, "memory adapter open failed\n");
		return 1;
	}

	enc = VencCreate(type);
	if (!enc) {
		fprintf(stderr, "VencCreate failed\n");
		goto out_mem;
	}

	if (type == VENC_CODEC_H264) {
		VencH264Param p;

		memset(&p, 0, sizeof(p));
		p.bEntropyCodingCABAC = 1;
		p.nBitrate = bitrate;
		p.nFramerate = fps;
		p.nSrcFramerate = fps;
		p.nCodingMode = VENC_FRAME_CODING;
		p.nMaxKeyInterval = fps;
		p.sProfileLevel.nProfile = VENC_H264ProfileMain;
		p.sProfileLevel.nLevel = VENC_H264Level41;
		p.sQPRange.nMinqp = 10;
		p.sQPRange.nMaxqp = 50;
		p.sQPRange.nMinPqp = 10;
		p.sQPRange.nMaxPqp = 50;
		p.sQPRange.nQpInit = 30;
		p.sRcParam.eRcMode = AW_CBR;
		VencSetParameter(enc, VENC_IndexParamSetVbvSize, &vbv);
		VencSetParameter(enc, VENC_IndexParamH264Param, &p);
	} else {
		VencSetParameter(enc, VENC_IndexParamSetVbvSize, &vbv);
		VencSetParameter(enc, VENC_IndexParamJpegQuality, &quality);
	}

	memset(&base, 0, sizeof(base));
	base.memops = memops;
	base.nInputWidth = w;
	base.nInputHeight = h;
	base.nStride = w;
	base.nDstWidth = w;
	base.nDstHeight = h;
	base.eInputFormat = VENC_PIXEL_YUV420SP;
	if (VencInit(enc, &base) != 0) {
		fprintf(stderr, "VencInit failed\n");
		goto out_enc;
	}

	if (type == VENC_CODEC_H264) {
		VencHeaderData hdr;

		fout = fopen(out, "wb");
		if (!fout) {
			perror(out);
			goto out_enc;
		}
		memset(&hdr, 0, sizeof(hdr));
		if (VencGetParameter(enc, VENC_IndexParamH264SPSPPS, &hdr) == 0 &&
		    hdr.nLength)
			fwrite(hdr.pBuffer, 1, hdr.nLength, fout);
	}

	memset(&bp, 0, sizeof(bp));
	bp.nSizeY = ((w + 15) & ~15) * ((h + 15) & ~15);
	bp.nSizeC = bp.nSizeY / 2;
	for (i = 0; i < NUM_INBUF; i++) {
		memset(&inbuf[i], 0, sizeof(inbuf[i]));
		if (VencAllocateInputBuf(enc, &bp, &inbuf[i]) != 0) {
			fprintf(stderr, "VencAllocateInputBuf failed\n");
			goto out_enc;
		}
		inbuf_free[i] = 1;
	}

	memset(&cb, 0, sizeof(cb));
	cb.EventHandler = event_handler;
	cb.InputBufferDone = input_done;
	VencSetCallbacks(enc, &cb, NULL);
	VencStart(enc);

	t0 = now_us();
	for (i = 0; i < frames; i++) {
		VencOutputBuffer ob;
		int b = get_free_inbuf();
		VencInputBuffer *ib = &inbuf[b];
		int tries;

		if (fin) {
			size_t ys = (size_t)w * h, cs = ys / 2;

			if (fread(ib->pAddrVirY, 1, ys, fin) != ys ||
			    fread(ib->pAddrVirC, 1, cs, fin) != cs) {
				pthread_mutex_lock(&lock);
				inbuf_free[b] = 1;
				pthread_mutex_unlock(&lock);
				break;
			}
		} else {
			pattern(ib->pAddrVirY, ib->pAddrVirC, w, h, i);
		}
		ib->nPts = (long long)i * 1000000 / fps;
		ib->bNeedFlushCache = 1;
		if (VencQueueInputBuf(enc, ib) != 0) {
			fprintf(stderr, "VencQueueInputBuf failed\n");
			break;
		}

		for (tries = 0; tries < 300; tries++) {
			if (VencDequeueOutputBuf(enc, &ob) == 0)
				break;
			usleep(5000);
		}
		if (tries == 300) {
			fprintf(stderr, "frame %d: no bitstream (VE timeout?)\n", i);
			break;
		}

		if (type == VENC_CODEC_JPEG) {
			char name[512];

			if (frames == 1)
				snprintf(name, sizeof(name), "%s", out);
			else
				snprintf(name, sizeof(name), "%s.%03d", out, i);
			fout = fopen(name, "wb");
			if (!fout) {
				perror(name);
				VencQueueOutputBuf(enc, &ob);
				break;
			}
		}
		fwrite(ob.pData0, 1, ob.nSize0, fout);
		if (ob.nSize1)
			fwrite(ob.pData1, 1, ob.nSize1, fout);
		if (type == VENC_CODEC_JPEG) {
			fclose(fout);
			fout = NULL;
		}
		VencQueueOutputBuf(enc, &ob);
		encoded++;
	}

	if (encoded) {
		double s = (now_us() - t0) / 1e6;

		fprintf(stderr, "%s %dx%d: %d frames in %.2f s (%.1f fps)\n",
			codec, w, h, encoded, s, encoded / s);
		ret = 0;
	}

out_enc:
	if (fout)
		fclose(fout);
	VencDestroy(enc);
out_mem:
	CdcMemClose(memops);
	if (fin && fin != stdin)
		fclose(fin);
	return ret;
}
