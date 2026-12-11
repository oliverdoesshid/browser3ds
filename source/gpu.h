/* The GPU side of browser3ds: one staging block for the pictures and the
 * hardware copy that tiles them into a texture. */
#ifndef BROWSER3DS_GPU_H
#define BROWSER3DS_GPU_H

#include <stddef.h>

#include "img.h"

/* The biggest texture of the browser fits in this canvas: the same 256 x
 * 256 box that the picture fit uses. */
#define GPU_CANVAS_W IMG_TEX_W
#define GPU_CANVAS_H IMG_TEX_H

/* Bytes of the staging block (0 before the first picture). */
size_t gpu_canvas_bytes(void);

/* Copy a linear RGB565 picture into the staging block and let the GPU put
 * it in the tiled texture dstTex with one GX_DisplayTransfer. No CPU
 * tiling. Returns 0 on success, -1 when the GPU copy can not start. */
int gpu_upload_rgb565(void *dstTex, const unsigned short *src, int w, int h);

/* Linear RAM left in the console, in bytes. */
unsigned int gpu_linear_free(void);

#endif
