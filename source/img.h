/*
 * img.h - pictures from web pages, decoded and fitted to the screen.
 *
 * The decoding is done by stb_image (JPEG, PNG, GIF, BMP), a public domain
 * single header library. This file adds the two things the browser needs:
 * a small RGB565 picture for the screen, and a letterboxed fit into a box
 * that the texture allows.
 */
#ifndef BROWSER3DS_IMG_H
#define BROWSER3DS_IMG_H

/* The texture of a picture is at most 256 x 256 pixels, and a YouTube
 * thumbnail at most 128 x 128: 128 KiB and 32 KiB in RGB565. */
#define IMG_TEX_W 256
#define IMG_TEX_H 256
#define IMG_THUMB 128

typedef struct {
	int width;
	int height;
	unsigned short *pixels; /* width * height, RGB565, top row first */
} Img;

/* Decode a picture into RGB888. The caller frees *rgb. Returns 0 on
 * success, -1 when the file can not be read, -2 when the format is not
 * one we know, -3 when the picture is too big. */
int img_load(const char *path, unsigned char **rgb, int *w, int *h);

/* Shrink or grow a picture into a box of maxW x maxH, keeping the shape.
 * A picture smaller than the box keeps its own size. Returns 0 on
 * success, -4 on memory failure. */
int img_fit_box(const unsigned char *rgb, int w, int h, int maxW, int maxH,
		Img *out);

/* Both steps in one call. */
int img_load_fit_box(const char *path, int maxW, int maxH, Img *out);

void img_free(Img *img);

/* Free the shared buffer that the fitted pictures use. The next picture
 * makes it again. Call it when the page changes and at exit. */
void img_arena_free(void);

/* Rearrange an RGB565 picture into the block order the 3DS GPU reads.
 * The width and height must be multiples of 8. dst and src may not
 * overlap. */
void img_tile(const unsigned short *src, int w, int h, unsigned short *dst);

/* The same, for a picture that sits in the top left corner of a bigger
 * texture of dstW by dstH pixels. Only the blocks of the picture are
 * written, so the rest of the texture keeps what it had. */
void img_tile_to(const unsigned short *src, int w, int h, unsigned short *dst,
		 int dstW, int dstH);

/* The reverse, for tests and for reading a texture back. */
void img_untile(const unsigned short *src, int w, int h, unsigned short *dst);

/* 1 when the address ends in a picture file name the decoder can try. */
int img_url_is_image(const char *url);

#endif
