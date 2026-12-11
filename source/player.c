/*
 * player.c - play an MP4 file with the hardware H.264 decoder. See player.h.
 *
 * The decoder wants one access unit at a time, in Annex B form, inside the
 * linear memory area. The picture comes back as RGB565 pixels, which are
 * copied into a texture and drawn on the top screen.
 */
#include "player.h"

#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "img.h"
#include "mp4.h"

#define TOP_W 400
#define TOP_H 240

#define C_BG   C2D_Color32(8, 8, 12, 255)
#define C_BG2  C2D_Color32(20, 20, 26, 255)
#define C_TEXT C2D_Color32(235, 235, 235, 255)
#define C_DIM  C2D_Color32(150, 150, 165, 255)
#define C_BAR  C2D_Color32(60, 130, 210, 255)

/* The decoder work buffer, the input unit and the picture. */
static void *sWork = NULL;
static u8 *sRaw = NULL;
static u8 *sNal = NULL;
static u32 sNalSize = 0;
static u8 *sOut = NULL;
static u32 sOutSize = 0;
static u16 *sTiled = NULL;
static u32 sOutW = 0;
static u32 sOutH = 0;
static int sMvdUp = 0;

static C3D_Tex sTex;
static int sTexUp = 0;
static u32 sTexW = 0;
static u32 sTexH = 0;
static C2D_TextBuf sBuf = NULL;

/* Milliseconds on the system clock. The tick counter changes speed with
 * the CPU clock, so it is not used for timing. */
static u64 now_ms(void)
{
	return osGetTime();
}

static void draw_text(const char *s, float x, float y, float scale, u32 color)
{
	C2D_Text t;

	if (!s || !*s)
		return;
	C2D_TextParse(&t, sBuf, s);
	C2D_TextOptimize(&t);
	C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, scale, scale, color);
}

/* The H.264 level of the stream, as the decoder numbers it. */
static u32 mvd_level(const unsigned char *sps, u32 len)
{
	u32 idc;

	if (!sps || len < 4)
		return MVD_H264_LEVEL_3_1;
	idc = sps[3];
	switch (idc) {
	case 9:  return MVD_H264_LEVEL_1_0B;
	case 10: return MVD_H264_LEVEL_1_0;
	case 11: return MVD_H264_LEVEL_1_1;
	case 12: return MVD_H264_LEVEL_1_2;
	case 13: return MVD_H264_LEVEL_1_3;
	case 20: return MVD_H264_LEVEL_2_0;
	case 21: return MVD_H264_LEVEL_2_1;
	case 22: return MVD_H264_LEVEL_2_2;
	case 30: return MVD_H264_LEVEL_3_0;
	case 31: return MVD_H264_LEVEL_3_1;
	case 32: return MVD_H264_LEVEL_3_2;
	case 40: return MVD_H264_LEVEL_4_0;
	case 41: return MVD_H264_LEVEL_4_1;
	case 42: return MVD_H264_LEVEL_4_2;
	case 50: return MVD_H264_LEVEL_5_0;
	case 51: return MVD_H264_LEVEL_5_1;
	default: break;
	}
	return (idc >= 52) ? MVD_H264_LEVEL_5_2 : MVD_H264_LEVEL_4_0;
}

static void mvd_stop(void)
{
	if (sMvdUp) {
		mvdstdExit();
		sMvdUp = 0;
	}
	if (sWork) {
		linearFree(sWork);
		sWork = NULL;
	}
	if (sOut) {
		linearFree(sOut);
		sOut = NULL;
	}
	if (sTiled) {
		linearFree(sTiled);
		sTiled = NULL;
	}
}

static void player_free(void)
{
	mvd_stop();
	if (sTexUp) {
		C3D_TexDelete(&sTex);
		sTexUp = 0;
	}
	if (sRaw) {
		linearFree(sRaw);
		sRaw = NULL;
	}
	if (sNal) {
		linearFree(sNal);
		sNal = NULL;
	}
	if (sBuf) {
		C2D_TextBufDelete(sBuf);
		sBuf = NULL;
	}
}

static u32 next_pow2(u32 v)
{
	u32 p = 64;

	while (p < v && p < 4096)
		p <<= 1;
	return p;
}

/* Start the decoder for this picture size. Returns 0 on success. */
static int mvd_start(const Mp4 *m, u32 inW, u32 inH, u32 outW, u32 outH)
{
	MVDSTD_CalculateWorkBufSizeConfig calc;
	MVDSTD_Config cfg;
	Result rc;
	u32 size = 0;

	memset(&calc, 0, sizeof(calc));
	calc.level.enable = 1;
	calc.level.flag = MVD_CALC_WITH_LEVEL_FLAG_ENABLE_CALC |
			  MVD_CALC_WITH_LEVEL_FLAG_ENABLE_EXTRA_OP |
			  MVD_CALC_WITH_LEVEL_FLAG_UNK;
	calc.level.level = (u8)mvd_level(m->sps, m->spsLen);
	calc.width = inW;
	calc.height = inH;
	if (R_SUCCEEDED(mvdstdCalculateBufferSize(&calc, &size)) && size > 0)
		size += 0x2000; /* the note on 3dbrew asks for a little more */
	else
		size = MVD_DEFAULT_WORKBUF_SIZE;

	sWork = linearMemAlign(size, 0x1000);
	if (!sWork)
		return -1;

	rc = mvdstdInit(MVDMODE_VIDEOPROCESSING, MVD_INPUT_H264, MVD_OUTPUT_RGB565,
			size, NULL);
	if (R_FAILED(rc)) {
		linearFree(sWork);
		sWork = NULL;
		return -1;
	}
	sMvdUp = 1;

	/* The picture sits in the corner of a power of two texture, so the
	 * whole texture can be uploaded every frame without reading past
	 * the buffer the decoder writes. */
	sOutW = outW;
	sOutH = outH;
	sTexW = next_pow2(outW);
	sTexH = next_pow2(outH);
	sOutSize = sTexW * sTexH * 2;
	sOut = (u8 *)linearMemAlign(sOutSize, 0x1000);
	if (!sOut)
		return -1;
	memset(sOut, 0, sOutSize);
	sTiled = (u16 *)linearMemAlign(sOutSize, 0x1000);
	if (!sTiled)
		return -1;
	memset(sTiled, 0, sOutSize);

	mvdstdGenerateDefaultConfig(&cfg, inW, inH, outW, outH, NULL,
				    (u32 *)sOut, NULL);
	MVDSTD_SetConfig(&cfg);
	return 0;
}

/* 1 when the decoder wrote nothing into the picture buffer. */
static int out_blank(void)
{
	u32 i;

	if (!sOut)
		return 1;
	for (i = 0; i < sOutW * sOutH * 2; i++) {
		if (sOut[i] != 0)
			return 0;
	}
	return 1;
}

/* Send one parameter set, with the three byte prefix the decoder wants. */
static void send_param(const unsigned char *data, u32 len)
{
	if (!data || len == 0 || !sNal || len + 3 > sNalSize)
		return;
	sNal[0] = 0;
	sNal[1] = 0;
	sNal[2] = 1;
	memcpy(sNal + 3, data, len);
	mvdstdProcessVideoFrame(sNal, len + 3, 0, NULL);
}

/* Copy the picture into the texture and draw it on the top screen. */
static void draw_picture(C3D_RenderTarget *top)
{
	Tex3DS_SubTexture sub;
	C2D_Image img;
	float scale = 1.0f;
	float w = (float)sOutW;
	float h = (float)sOutH;
	float x;
	float y;

	if (!sTexUp || !sOut || !sTiled)
		return;
	/* the GPU reads a texture as 8x8 blocks, so the picture is put in
	 * that order first */
	img_tile((const unsigned short *)sOut, (int)sTexW, (int)sTexH, sTiled);
	/* the DMA engine reads the tiled copy, so it must leave the CPU cache */
	GSPGPU_FlushDataCache(sTiled, sOutSize);
	C3D_TexUpload(&sTex, sTiled);
	C3D_TexFlush(&sTex);

	sub.width = (u16)sOutW;
	sub.height = (u16)sOutH;
	sub.left = 0.0f;
	sub.top = 1.0f;
	sub.right = (float)sOutW / (float)sTexW;
	sub.bottom = 1.0f - (float)sOutH / (float)sTexH;

	img.tex = &sTex;
	img.subtex = &sub;
	if (w > TOP_W || h > TOP_H) {
		float sx = (float)TOP_W / w;
		float sy = (float)TOP_H / h;

		scale = (sx < sy) ? sx : sy;
	}
	x = ((float)TOP_W - w * scale) / 2.0f;
	y = ((float)TOP_H - h * scale) / 2.0f;
	C2D_SceneBegin(top);
	C2D_DrawImageAt(img, x, y, 0.5f, NULL, scale, scale);
}

static void draw_status(C3D_RenderTarget *bot, const char *title, u32 ms,
			u32 total, int paused, const char *note,
			const char *sound)
{
	char time[64];
	u32 secs = ms / 1000;
	u32 tsecs = total / 1000;
	float frac = total ? (float)ms / (float)total : 0.0f;

	C2D_SceneBegin(bot);
	snprintf(time, sizeof(time), "%lu:%02lu / %lu:%02lu",
		 (unsigned long)(secs / 60), (unsigned long)(secs % 60),
		 (unsigned long)(tsecs / 60), (unsigned long)(tsecs % 60));
	/* the title is drawn from the caller's view: no copy per frame */
	draw_text(title ? title : "", 8.0f, 10.0f, 0.5f, C_TEXT);
	draw_text(time, 8.0f, 32.0f, 0.55f, C_TEXT);
	if (paused)
		draw_text("Paused", 8.0f, 56.0f, 0.55f, C_BAR);
	if (note && note[0])
		draw_text(note, 8.0f, 78.0f, 0.45f, C_DIM);

	C2D_DrawRectSolid(8.0f, 104.0f, 0.1f, 304.0f, 8.0f, C_BG2);
	if (frac < 0.0f)
		frac = 0.0f;
	if (frac > 1.0f)
		frac = 1.0f;
	C2D_DrawRectSolid(8.0f, 104.0f, 0.2f, 304.0f * frac, 8.0f, C_BAR);

	draw_text("A pause   B stop", 8.0f, 132.0f, 0.5f, C_DIM);
	draw_text("LEFT / RIGHT jump 10 seconds", 8.0f, 152.0f, 0.5f, C_DIM);
	if (sound && sound[0])
		draw_text(sound, 8.0f, 172.0f, 0.45f, C_DIM);
}

/* Find the key frame at or before this sample. */
static u32 key_before(const Mp4 *m, u32 sample)
{
	u32 i = sample;

	while (i > 0 && !mp4_is_key(m, i))
		i--;
	return i;
}

int player_available(void)
{
	static int known = 0;
	static int yes = 0;

	if (!known) {
		bool isNew = false;

		if (R_FAILED(APT_CheckNew3DS(&isNew)))
			isNew = false;
		yes = isNew ? 1 : 0;
		known = 1;
	}
	return yes;
}

int player_play(const char *path, const char *title, C3D_RenderTarget *top,
		C3D_RenderTarget *bot)
{
	Mp4 m;
	u32 inW, inH;
	u32 i;
	u32 totalMs;
	u64 startMs;
	u64 frameMs;
	int paused = 0;
	int rc;
	int result = 0;
	int firstFrame = 1;
	int shownAny = 0;  /* at least one picture reached the screen */
	u64 lastShownMs = 0;  /* wall clock of the last drawn picture */
	int triedFallback = 0;
	int late = 0;      /* late frames skipped in a row */
	u32 shownMs = 0;
	u32 botMs = 0;     /* time on the bottom screen at the last draw */
	int botDrawn = 0;  /* the bottom screen holds the current status */
	char note[96];
	char sound[120];

	if (!path || !top || !bot)
		return -3;
	/* the H.264 decoder is a New 3DS part; an Old model never has it */
	if (!player_available())
		return -2;
	memset(&m, 0, sizeof(m));
	rc = mp4_open(&m, path);
	if (rc != 0)
		return (rc == MP4_ERR_NOVIDEO) ? -1 : -3;

	sBuf = C2D_TextBufNew(2048);
	if (!sBuf) {
		mp4_close(&m);
		return -3;
	}

	inW = (m.width + 15u) & ~15u;
	inH = (m.height + 15u) & ~15u;
	totalMs = m.timescale ? (u32)((u64)m.duration * 1000u / m.timescale) : 0;

	/* A small picture needs no scaling. A big one is drawn at 400x240,
	 * which keeps the copy small and the texture cheap. */
	{
		u32 outW = (inW <= TOP_W && inH <= TOP_H) ? inW : TOP_W;
		u32 outH = (inW <= TOP_W && inH <= TOP_H) ? inH : TOP_H;

		if (mvd_start(&m, inW, inH, outW, outH) != 0) {
			mp4_close(&m);
			player_free();
			return -2;
		}
	}

	sNalSize = m.maxSample + 64 * 1024;
	sRaw = (u8 *)linearMemAlign(m.maxSample + 16, 0x1000);
	sNal = (u8 *)linearMemAlign(sNalSize, 0x1000);
	if (!sRaw || !sNal) {
		mp4_close(&m);
		player_free();
		return -3;
	}

	if (!C3D_TexInit(&sTex, (u16)sTexW, (u16)sTexH, GPU_RGB565)) {
		mp4_close(&m);
		player_free();
		return -3;
	}
	sTexUp = 1;
	C3D_TexSetFilter(&sTex, GPU_LINEAR, GPU_LINEAR);

	send_param(m.sps, m.spsLen);
	send_param(m.pps, m.ppsLen);

	frameMs = m.timescale ? (u64)m.frameTicks * 1000ULL / m.timescale : 33ULL;
	if (frameMs == 0)
		frameMs = 33;
	startMs = now_ms();
	i = 0;
	note[0] = 0;
	if (!m.hasAudio)
		snprintf(sound, sizeof(sound),
			 "Sound: no. The file has no sound track.");
	else if (m.audioAac)
		snprintf(sound, sizeof(sound),
			 "Sound: no. The track is AAC; this console has no "
			 "AAC decoder.");
	else if (m.audioPcm)
		snprintf(sound, sizeof(sound),
			 "Sound: no. The player keeps to the picture.");
	else
		snprintf(sound, sizeof(sound),
			 "Sound: no. The track is not one this console can "
			 "play.");

	while (i < m.sampleCount) {
		long n;
		long ab;
		Result prc;

		hidScanInput();
		if (!aptMainLoop()) {
			result = 1;
			break;
		}
		{
			u32 down = hidKeysDown();

			if (down & KEY_B) {
				result = 1;
				break;
			}
			if (down & KEY_A) {
				paused = !paused;
				botDrawn = 0; /* the pause word changes */
			}
			if (down & (KEY_LEFT | KEY_RIGHT)) {
				u32 here = mp4_sample_ms(&m, i);
				u32 want = (down & KEY_RIGHT) ? here + 10000
							     : (here > 10000 ? here - 10000 : 0);
				u32 s = key_before(&m, mp4_sample_at(&m, want));
				u32 outW = sOutW;
				u32 outH = sOutH;

				/* a fresh decoder is the clean way to jump */
				mvd_stop();
				if (mvd_start(&m, inW, inH, outW, outH) != 0) {
					result = -2;
					break;
				}
				send_param(m.sps, m.spsLen);
				send_param(m.pps, m.ppsLen);
				i = s;
				startMs = now_ms() - (u64)mp4_sample_ms(&m, i);
				firstFrame = 1;
				botDrawn = 0; /* the time and the bar moved */
				continue;
			}
		}

		if (paused) {
			/* the picture and the status do not change while the
			 * reader is away: draw them once, then wait */
			if (!botDrawn) {
				C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
				C2D_TextBufClear(sBuf);
				C2D_TargetClear(top, C_BG);
				draw_picture(top);
				C2D_TargetClear(bot, C_BG2);
				draw_status(bot, title, shownMs, totalMs, 1, note,
					    sound);
				C3D_FrameEnd(0);
				botMs = shownMs;
				botDrawn = 1;
			}
			svcSleepThread(16000000LL);
			continue;
		}

		/* A decoder that stops writing pictures is a stall: give the
		 * caller a chance to try the next stream. */
		if (shownAny && now_ms() - lastShownMs > 8000ULL) {
			result = -4;
			break;
		}

		n = mp4_sample(&m, i, sRaw, m.maxSample + 16);
		if (n <= 0) {
			result = -3;
			break;
		}
		ab = mp4_annexb(sRaw, (size_t)n, m.nalLenSize, sNal, sNalSize);
		if (ab <= 0) {
			i++;
			continue;
		}
		/* the decoder reads the unit through the GPU, so the written
		 * bytes must leave the data cache first */
		GSPGPU_FlushDataCache(sNal, (u32)ab);
		prc = mvdstdProcessVideoFrame(sNal, (size_t)ab, 0, NULL);
		if (!MVD_CHECKNALUPROC_SUCCESS(prc)) {
			/* a broken unit is skipped, the stream goes on */
			i++;
			continue;
		}
		if (firstFrame) {
			/* the first unit is sent twice: the decoder needs a
			 * second look before it writes the first picture */
			mvdstdProcessVideoFrame(sNal, (size_t)ab, 0, NULL);
			firstFrame = 0;
		}

		{
			Result rrc = mvdstdRenderVideoFrame(NULL, true);
			int guard = 0;

			while (rrc == MVD_STATUS_BUSY && guard++ < 200)
				rrc = mvdstdRenderVideoFrame(NULL, true);
		}
		/* the decoder wrote the picture through the GPU: the CPU must
		 * throw away its old copy before it reads the frame */
		if (sOut)
			GSPGPU_InvalidateDataCache(sOut, sOutSize);

		/* Some streams refuse a smaller output. When nothing was
		 * written, start again at the stream size. */
		if (!triedFallback && i > 2 && out_blank()) {
			triedFallback = 1;
			if (inW <= 1024 && inH <= 512) {
				mvd_stop();
				if (sTexUp) {
					C3D_TexDelete(&sTex);
					sTexUp = 0;
				}
				if (mvd_start(&m, inW, inH, inW, inH) != 0) {
					result = -2;
					break;
				}
				if (!C3D_TexInit(&sTex, (u16)sTexW, (u16)sTexH, GPU_RGB565)) {
					result = -3;
					break;
				}
				sTexUp = 1;
				C3D_TexSetFilter(&sTex, GPU_LINEAR, GPU_LINEAR);
				send_param(m.sps, m.spsLen);
				send_param(m.pps, m.ppsLen);
				i = 0;
				startMs = now_ms();
				firstFrame = 1;
				continue;
			}
			snprintf(note, sizeof(note), "The decoder did not scale this video.");
		}

		shownMs = mp4_sample_ms(&m, i);

		/* Behind the stream? Do not show this picture: decode the next
		 * one at once, so the picture catches up with the clock. 80 ms
		 * is about two frames at 30 a second. After six skips the
		 * decoder is slower than the stream: draw this picture and move
		 * the clock to it, or the screen would stay on one frame. */
		if (now_ms() > startMs + shownMs + 80ULL) {
			if (late < 6) {
				late++;
				i++;
				continue;
			}
			startMs = now_ms() - shownMs;
		}
		late = 0;

		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
		C2D_TextBufClear(sBuf);
		C2D_TargetClear(top, C_BG);
		draw_picture(top);
		/* the status shows seconds: a draw every 250 ms is enough, and
		 * the picture keeps the rest of the frames */
		if (!botDrawn || shownMs < botMs || shownMs - botMs >= 250) {
			C2D_TargetClear(bot, C_BG2);
			draw_status(bot, title, shownMs, totalMs, 0, note, sound);
			botMs = shownMs;
			botDrawn = 1;
		}
		C3D_FrameEnd(0);
		shownAny = 1;
		lastShownMs = now_ms();

		i++;

		/* wait for the moment this frame is due */
		{
			u64 due = startMs + (u64)mp4_sample_ms(&m, i);
			u64 now = now_ms();

			if (due > now + 1ULL) {
				u64 wait = due - now;

				if (wait > 100ULL)
					wait = 100ULL;
				svcSleepThread((s64)(wait * 1000000ULL));
			}
		}
	}

	/* A stream that never put one picture on the screen is not a video
	 * that ended: the caller can try the next stream. */
	if (result == 0 && m.sampleCount > 0 && !shownAny)
		result = -4;
	mp4_close(&m);
	player_free();
	return result;
}
