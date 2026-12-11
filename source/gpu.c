#include <string.h>

#include <3ds.h>
#include <citro3d.h>

#include "gpu.h"

/* The staging block of the GPU. The DMA engine reads it, so it has to be
 * 32-byte aligned and in linear RAM. It is made once with
 * linearMemAlign(size, 32) and kept for the whole session: the pool has
 * one fixed slot, the heap never sees it again, and linear RAM gets no
 * holes from the pictures. */
static void *sCanvas;

static void *gpu_canvas(void)
{
	if (!sCanvas)
		sCanvas = linearMemAlign((size_t)GPU_CANVAS_W * GPU_CANVAS_H * 2,
					 32);
	return sCanvas;
}

size_t gpu_canvas_bytes(void)
{
	return sCanvas ? (size_t)GPU_CANVAS_W * GPU_CANVAS_H * 2 : 0;
}

unsigned int gpu_linear_free(void)
{
	return (unsigned int)linearSpaceFree();
}

int gpu_upload_rgb565(void *dstTex, const unsigned short *src, int w, int h)
{
	unsigned char *canvas = (unsigned char *)gpu_canvas();
	size_t rowBytes;
	int y;
	int tileRows;

	if (!canvas || !dstTex || !src || w <= 0 || h <= 0 ||
	    w > GPU_CANVAS_W || h > GPU_CANVAS_H)
		return -1;
	rowBytes = (size_t)w * 2;
	for (y = 0; y < h; y++)
		memcpy(canvas + (size_t)y * GPU_CANVAS_W * 2,
		       (const unsigned char *)src + (size_t)y * rowBytes,
		       rowBytes);
	/* Only the tile rows of the picture move, and the GPU writes them in
	 * the tiled order of a texture: no CPU tiling. */
	tileRows = (h + 7) & ~7;
	if (tileRows > GPU_CANVAS_H)
		tileRows = GPU_CANVAS_H;
	/* the rows the CPU just wrote must be in FCRAM before the copy */
	GSPGPU_FlushDataCache(canvas, (u32)tileRows * GPU_CANVAS_W * 2);
	GX_DisplayTransfer(
		(u32 *)(void *)canvas, GX_BUFFER_DIM(GPU_CANVAS_W, tileRows),
		(u32 *)dstTex, GX_BUFFER_DIM(GPU_CANVAS_W, tileRows),
		GX_TRANSFER_OUT_TILED(1) |
			GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |
			GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565));
	/* the PPF event says when the copy is in the texture */
	gspWaitForPPF();
	return 0;
}
