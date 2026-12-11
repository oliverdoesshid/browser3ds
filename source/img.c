/*
 * img.c - pictures from web pages. See img.h.
 */
#include "img.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"

/* A picture bigger than this is refused, so one page can not eat the RAM. */
#define IMG_PIXEL_MAX (8L * 1000L * 1000L)
/* No side is longer than this, whatever the pixel count says. */
#define IMG_SIDE_MAX 8192

/* One buffer for the fitted (RGB565) picture. Pictures are made one at a
 * time, so the buffer of the last one is free for the next: a page with
 * 20 pictures does not malloc and free 20 times. */
static unsigned short *sFit;
static size_t sFitCap;

static unsigned short *fit_buffer(size_t need)
{
	if (need > sFitCap) {
		unsigned short *p = (unsigned short *)realloc(sFit, need);

		if (!p)
			return NULL;
		sFit = p;
		sFitCap = need;
	}
	return sFit;
}

void img_arena_free(void)
{
	free(sFit);
	sFit = NULL;
	sFitCap = 0;
}

int img_load(const char *path, unsigned char **rgb, int *w, int *h)
{
	int comp = 0;
	unsigned char *p;
	int width = 0;
	int height = 0;

	if (!path || !rgb || !w || !h)
		return -1;
	*rgb = NULL;
	*w = 0;
	*h = 0;

	if (!stbi_info(path, &width, &height, &comp))
		return -2;
	if (width <= 0 || height <= 0)
		return -2;
	if (width > IMG_SIDE_MAX || height > IMG_SIDE_MAX)
		return -3;
	if ((long)width * (long)height > IMG_PIXEL_MAX)
		return -3;

	p = stbi_load(path, &width, &height, &comp, 3);
	if (!p)
		return -2;
	*rgb = p;
	*w = width;
	*h = height;
	return 0;
}

static unsigned short to565(const unsigned char *p)
{
	return (unsigned short)(((unsigned)p[0] & 0xF8) << 8 |
				((unsigned)p[1] & 0xFC) << 3 |
				((unsigned)p[2] >> 3));
}

int img_fit_box(const unsigned char *rgb, int w, int h, int maxW, int maxH,
		Img *out)
{
	int dw, dh;
	int x, y;
	unsigned short *dst;

	if (!rgb || !out || w <= 0 || h <= 0 || maxW < 1 || maxH < 1)
		return -2;
	memset(out, 0, sizeof(*out));

	/* keep the shape, and never pass the box */
	dw = w;
	dh = h;
	if (dw > maxW || dh > maxH) {
		if ((long)dw * maxH >= (long)dh * maxW) {
			dw = maxW;
			dh = (int)(((long)h * maxW) / w);
		} else {
			dh = maxH;
			dw = (int)(((long)w * maxH) / h);
		}
	}
	if (dw < 1)
		dw = 1;
	if (dh < 1)
		dh = 1;

	dst = fit_buffer((size_t)dw * (size_t)dh * sizeof(unsigned short));
	if (!dst)
		return -4;

	if (dw == w && dh == h) {
		for (y = 0; y < h; y++) {
			const unsigned char *row = rgb + (size_t)y * (size_t)w * 3;

			for (x = 0; x < w; x++)
				dst[(size_t)y * (size_t)dw + x] = to565(row + (size_t)x * 3);
		}
	} else if (dw < w) {
		/* box average: every screen pixel takes the mean of its source
		 * square, so a downscaled photo keeps its smooth look */
		for (y = 0; y < dh; y++) {
			int sy0 = (int)(((long)y * h) / dh);
			int sy1 = (int)(((long)(y + 1) * h) / dh);

			if (sy1 <= sy0)
				sy1 = sy0 + 1;
			if (sy1 > h)
				sy1 = h;
			for (x = 0; x < dw; x++) {
				int sx0 = (int)(((long)x * w) / dw);
				int sx1 = (int)(((long)(x + 1) * w) / dw);
				unsigned long r = 0, g = 0, b = 0;
				unsigned long n = 0;
				int sx, sy;

				if (sx1 <= sx0)
					sx1 = sx0 + 1;
				if (sx1 > w)
					sx1 = w;
				for (sy = sy0; sy < sy1; sy++) {
					const unsigned char *row = rgb + ((size_t)sy * (size_t)w + (size_t)sx0) * 3;

					for (sx = sx0; sx < sx1; sx++) {
						r += row[0];
						g += row[1];
						b += row[2];
						row += 3;
						n++;
					}
				}
				if (n == 0)
					n = 1;
				{
					unsigned char c[3];

					c[0] = (unsigned char)(r / n);
					c[1] = (unsigned char)(g / n);
					c[2] = (unsigned char)(b / n);
					dst[(size_t)y * (size_t)dw + x] = to565(c);
				}
			}
		}
	} else {
		for (y = 0; y < dh; y++) {
			int sy = (int)(((long)y * h) / dh);

			if (sy >= h)
				sy = h - 1;
			for (x = 0; x < dw; x++) {
				int sx = (int)(((long)x * w) / dw);

				if (sx >= w)
					sx = w - 1;
				dst[(size_t)y * (size_t)dw + x] =
					to565(rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3);
			}
		}
	}

	out->width = dw;
	out->height = dh;
	out->pixels = dst;
	return 0;
}

int img_load_fit_box(const char *path, int maxW, int maxH, Img *out)
{
	unsigned char *rgb = NULL;
	int w = 0, h = 0;
	int rc;

	if (!out)
		return -1;
	memset(out, 0, sizeof(*out));
	rc = img_load(path, &rgb, &w, &h);
	if (rc != 0)
		return rc;
	rc = img_fit_box(rgb, w, h, maxW, maxH, out);
	free(rgb);
	return rc;
}

void img_free(Img *img)
{
	if (!img)
		return;
	/* the shared buffer stays for the next picture */
	if (img->pixels != sFit)
		free(img->pixels);
	memset(img, 0, sizeof(*img));
}

/* The 3DS GPU keeps a texture as 8x8 tiles, side by side in rows. Inside a
 * tile the pixels are in Morton order: the low bit of x, then of y, then
 * the next bits. */
static unsigned tile_index(unsigned x, unsigned y)
{
	unsigned m = 0;
	unsigned i;

	for (i = 0; i < 3; i++) {
		m |= ((x >> i) & 1u) << (2 * i);
		m |= ((y >> i) & 1u) << (2 * i + 1);
	}
	return m;
}

void img_tile_to(const unsigned short *src, int w, int h, unsigned short *dst,
		 int dstW, int dstH)
{
	int bw = dstW / 8;
	int bx, by, x, y;

	if (!src || !dst || w <= 0 || h <= 0 || dstW < w || dstH < h ||
	    (dstW & 7) || (dstH & 7))
		return;
	for (by = 0; by * 8 < h; by++) {
		for (bx = 0; bx * 8 < w; bx++) {
			unsigned short *blk = dst + (size_t)(by * bw + bx) * 64;

			for (y = 0; y < 8; y++) {
				int sy = by * 8 + y;
				const unsigned short *row;

				if (sy >= h)
					break;
				row = src + (size_t)sy * (size_t)w + (size_t)bx * 8;
				for (x = 0; x < 8; x++) {
					if (bx * 8 + x >= w)
						break;
					blk[tile_index((unsigned)x, (unsigned)y)] = row[x];
				}
			}
		}
	}
}

void img_tile(const unsigned short *src, int w, int h, unsigned short *dst)
{
	img_tile_to(src, w, h, dst, w, h);
}

void img_untile(const unsigned short *src, int w, int h, unsigned short *dst)
{
	int bw = w / 8;
	int bx, by, x, y;

	if (!src || !dst || w <= 0 || h <= 0 || (w & 7) || (h & 7))
		return;
	for (by = 0; by < h / 8; by++) {
		for (bx = 0; bx < bw; bx++) {
			const unsigned short *blk = src + (size_t)(by * bw + bx) * 64;

			for (y = 0; y < 8; y++) {
				unsigned short *row = dst + (size_t)(by * 8 + y) * (size_t)w +
						      (size_t)bx * 8;

				for (x = 0; x < 8; x++)
					row[x] = blk[tile_index((unsigned)x, (unsigned)y)];
			}
		}
	}
}

int img_url_is_image(const char *url)
{
	static const char *exts[] = { "jpg", "jpeg", "png", "gif", "bmp", NULL };
	const char *end;
	size_t n;
	int i;

	if (!url)
		return 0;
	end = url + strcspn(url, "?#");
	n = (size_t)(end - url);
	for (i = 0; exts[i]; i++) {
		size_t k = strlen(exts[i]);
		size_t j;

		if (n < k + 2 || url[n - k - 1] != '.')
			continue;
		for (j = 0; j < k; j++) {
			if (tolower((unsigned char)url[n - k + j]) != exts[i][j])
				break;
		}
		if (j == k)
			return 1;
	}
	return 0;
}
