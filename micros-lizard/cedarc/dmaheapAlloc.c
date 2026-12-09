/*
 * libMemAdapter backend for mainline Linux: buffers come from a dma-buf
 * heap (CMA, physically contiguous) and the VE address is obtained from
 * /dev/cedar_dev (IOCTL_GET_IOMMU_ADDR imports the dma-buf into the VE
 * device). Replaces the vendor ionAlloc.c, which needs the Allwinner
 * 4.9 ION driver. Exposes the same ScMemOpsS table (__GetIonMemOpsS).
 */
#define LOG_TAG "dmaheapAlloc"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>

#include "cdc_log.h"
#include "sc_interface.h"
#include "ionMemory/ionAllocEntry.h"

#define CEDAR_DEV		"/dev/cedar_dev"
#define IOCTL_GET_IOMMU_ADDR	0x502
#define IOCTL_FREE_IOMMU_ADDR	0x503

struct cedar_iommu_param {
	int fd;
	unsigned int iommu_addr;
};

struct buf_node {
	struct buf_node *next;
	int fd;
	unsigned long phy;	/* VE (= physical, no IOMMU) address */
	unsigned long vir;
	unsigned int size;
};

static struct {
	int ref;
	int heap_fd;
	int cedar_fd;
	size_t total;
	struct buf_node *list;
} ctx = { .heap_fd = -1, .cedar_fd = -1 };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int open_heap(void)
{
	const char *env = getenv("CEDARC_DMA_HEAP");
	static const char *const names[] = {
		"reserved", "linux,cma", "default_cma_region", NULL
	};
	char path[256];
	DIR *d;
	struct dirent *e;
	int i, fd;

	if (env) {
		snprintf(path, sizeof(path), "/dev/dma_heap/%s", env);
		return open(path, O_RDWR | O_CLOEXEC);
	}
	for (i = 0; names[i]; i++) {
		snprintf(path, sizeof(path), "/dev/dma_heap/%s", names[i]);
		fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd >= 0)
			return fd;
	}
	/* any heap that is not "system" (system is not contiguous) */
	d = opendir("/dev/dma_heap");
	if (!d)
		return -1;
	fd = -1;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "system"))
			continue;
		snprintf(path, sizeof(path), "/dev/dma_heap/%s", e->d_name);
		fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd >= 0)
			break;
	}
	closedir(d);
	return fd;
}

static int dh_open(void)
{
	int ret = 0;

	pthread_mutex_lock(&lock);
	if (ctx.ref++ == 0) {
		ctx.heap_fd = open_heap();
		ctx.cedar_fd = open(CEDAR_DEV, O_RDWR | O_CLOEXEC);
		if (ctx.heap_fd < 0 || ctx.cedar_fd < 0) {
			loge("open dma heap (%d) or %s (%d) failed: %s",
			     ctx.heap_fd, CEDAR_DEV, ctx.cedar_fd,
			     strerror(errno));
			if (ctx.heap_fd >= 0)
				close(ctx.heap_fd);
			if (ctx.cedar_fd >= 0)
				close(ctx.cedar_fd);
			ctx.heap_fd = ctx.cedar_fd = -1;
			ctx.ref = 0;
			ret = -1;
		}
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

static void node_free(struct buf_node *n)
{
	struct cedar_iommu_param p = { .fd = n->fd };

	ioctl(ctx.cedar_fd, IOCTL_FREE_IOMMU_ADDR, &p);
	munmap((void *)n->vir, n->size);
	close(n->fd);
	ctx.total -= n->size;
	free(n);
}

static void dh_close(void)
{
	pthread_mutex_lock(&lock);
	if (ctx.ref > 0 && --ctx.ref == 0) {
		while (ctx.list) {
			struct buf_node *n = ctx.list;

			ctx.list = n->next;
			node_free(n);
		}
		close(ctx.heap_fd);
		close(ctx.cedar_fd);
		ctx.heap_fd = ctx.cedar_fd = -1;
	}
	pthread_mutex_unlock(&lock);
}

static int dh_total_size(void)
{
	return (int)(ctx.total >> 20);
}

static void *dh_palloc(int size, void *veOps, void *pVeopsSelf)
{
	struct dma_heap_allocation_data a;
	struct cedar_iommu_param p;
	struct buf_node *n = NULL;
	void *vir = MAP_FAILED;
	unsigned int len;

	(void)veOps;
	(void)pVeopsSelf;
	if (size <= 0)
		return NULL;
	len = (size + 4095) & ~4095u;

	pthread_mutex_lock(&lock);
	if (ctx.heap_fd < 0) {
		loge("allocator not opened");
		goto err;
	}

	memset(&a, 0, sizeof(a));
	a.len = len;
	a.fd_flags = O_RDWR | O_CLOEXEC;
	if (ioctl(ctx.heap_fd, DMA_HEAP_IOCTL_ALLOC, &a) < 0) {
		loge("DMA_HEAP_IOCTL_ALLOC %u failed: %s", len, strerror(errno));
		goto err;
	}

	vir = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, a.fd, 0);
	if (vir == MAP_FAILED) {
		loge("mmap dma-buf failed: %s", strerror(errno));
		goto err_fd;
	}

	p.fd = a.fd;
	p.iommu_addr = 0;
	if (ioctl(ctx.cedar_fd, IOCTL_GET_IOMMU_ADDR, &p) < 0) {
		loge("cedar GET_IOMMU_ADDR failed: %s", strerror(errno));
		goto err_map;
	}

	n = calloc(1, sizeof(*n));
	if (!n)
		goto err_imp;
	n->fd = a.fd;
	n->phy = p.iommu_addr;
	n->vir = (unsigned long)vir;
	n->size = len;
	n->next = ctx.list;
	ctx.list = n;
	ctx.total += len;
	logv("palloc %d -> vir %p phy 0x%lx", size, vir, n->phy);
	pthread_mutex_unlock(&lock);
	return vir;

err_imp:
	ioctl(ctx.cedar_fd, IOCTL_FREE_IOMMU_ADDR, &p);
err_map:
	munmap(vir, len);
err_fd:
	close(a.fd);
err:
	pthread_mutex_unlock(&lock);
	return NULL;
}

static void dh_pfree(void *pbuf, void *veOps, void *pVeopsSelf)
{
	struct buf_node **pp, *n;

	(void)veOps;
	(void)pVeopsSelf;
	if (!pbuf)
		return;

	pthread_mutex_lock(&lock);
	for (pp = &ctx.list; (n = *pp); pp = &n->next) {
		if (n->vir == (unsigned long)pbuf) {
			*pp = n->next;
			node_free(n);
			pthread_mutex_unlock(&lock);
			return;
		}
	}
	pthread_mutex_unlock(&lock);
	loge("pfree: unknown buffer %p", pbuf);
}

static struct buf_node *find_vir(unsigned long v)
{
	struct buf_node *n;

	for (n = ctx.list; n; n = n->next)
		if (v >= n->vir && v < n->vir + n->size)
			return n;
	return NULL;
}

static struct buf_node *find_phy(unsigned long p)
{
	struct buf_node *n;

	for (n = ctx.list; n; n = n->next)
		if (p >= n->phy && p < n->phy + n->size)
			return n;
	return NULL;
}

/* clean + invalidate the CPU caches for the whole buffer */
static void dh_flush_cache(void *addr, int size)
{
	struct dma_buf_sync s;
	struct buf_node *n;

	(void)size;
	pthread_mutex_lock(&lock);
	n = find_vir((unsigned long)addr);
	if (n) {
		s.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW;
		ioctl(n->fd, DMA_BUF_IOCTL_SYNC, &s);
		s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW;
		ioctl(n->fd, DMA_BUF_IOCTL_SYNC, &s);
	} else {
		logw("flush_cache: unknown buffer %p", addr);
	}
	pthread_mutex_unlock(&lock);
}

static void *dh_vir2phy(void *v)
{
	struct buf_node *n;
	unsigned long r = 0;

	if (!v)
		return NULL;
	pthread_mutex_lock(&lock);
	n = find_vir((unsigned long)v);
	if (n)
		r = n->phy + ((unsigned long)v - n->vir);
	else
		loge("vir2phy: unknown address %p", v);
	pthread_mutex_unlock(&lock);
	return (void *)r;
}

static void *dh_phy2vir(void *p)
{
	struct buf_node *n;
	unsigned long r = 0;

	if (!p)
		return NULL;
	pthread_mutex_lock(&lock);
	n = find_phy((unsigned long)p);
	if (n)
		r = n->vir + ((unsigned long)p - n->phy);
	else
		loge("phy2vir: unknown address %p", p);
	pthread_mutex_unlock(&lock);
	return (void *)r;
}

static int dh_memset(void *b, int c, size_t n) { memset(b, c, n); return -1; }
static int dh_copy(void *d, void *s, size_t n) { memcpy(d, s, n); return -1; }
static int dh_setup(void) { return -1; }
static int dh_shutdown(void) { return -1; }
static unsigned int dh_ve_addr_offset(void) { return 0; }

static void *dh_palloc_secure(int size, void *veOps, void *self)
{
	(void)size; (void)veOps; (void)self;
	loge("secure allocation not supported");
	return NULL;
}

static struct ScMemOpsS dmaheapMemOpsS = {
	.open			= dh_open,
	.close			= dh_close,
	.total_size		= dh_total_size,
	.palloc			= dh_palloc,
	.palloc_no_cache	= dh_palloc,
	.pfree			= dh_pfree,
	.flush_cache		= dh_flush_cache,
	.ve_get_phyaddr		= dh_vir2phy,
	.ve_get_viraddr		= dh_phy2vir,
	.cpu_get_phyaddr	= dh_vir2phy,
	.cpu_get_viraddr	= dh_phy2vir,
	.mem_set		= dh_memset,
	.mem_cpy		= dh_copy,
	.mem_read		= dh_copy,
	.mem_write		= dh_copy,
	.setup			= dh_setup,
	.shutdown		= dh_shutdown,
	.palloc_secure		= dh_palloc_secure,
	.get_ve_addr_offset	= dh_ve_addr_offset,
};

struct ScMemOpsS *__GetIonMemOpsS(void)
{
	return &dmaheapMemOpsS;
}
