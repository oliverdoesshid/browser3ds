/*
 * audio.c - play a WAV file with ndsp. See audio.h.
 *
 * The sound system wants PCM16 samples that sit in the linear memory area.
 * A ring of eight wave buffers holds about 0.37 s of sound. A worker thread
 * reads the card and converts the samples; the main thread flushes a buffer,
 * hands it to ndsp and draws. So the buttons and the picture never wait for
 * the card, and the DSP never runs out of data while a picture is drawn.
 */
#include "audio.h"

#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOP_W 400.0f
#define TOP_H 240.0f

#define A_CHN    0
#define A_BUFS   8
#define A_FRAMES 2048
/* start only when this many buffers wait, so a slow card cannot make the
 * first moment of the sound stutter */
#define A_PRIME  3
#define A_CH     2

#define C_BG   C2D_Color32(8, 8, 12, 255)
#define C_BG2  C2D_Color32(20, 20, 26, 255)
#define C_TEXT C2D_Color32(235, 235, 235, 255)
#define C_DIM  C2D_Color32(150, 150, 165, 255)
#define C_BAR  C2D_Color32(60, 130, 210, 255)

typedef struct {
	u16 *pcm;             /* A_FRAMES frames, stereo, in linear memory */
	ndspWaveBuf wb;
	volatile int free;    /* the worker may fill it */
	volatile int ready;   /* the worker filled it */
	u32 frames;           /* frames in this buffer */
} ABuf;

static ABuf sBuf[A_BUFS];
static FILE *sFile = NULL;
static u32 sDataStart = 0;
static u32 sDataBytes = 0;
static u32 sBytesFrame = 4;
static u32 sRate = 44100;
static u32 sTotalFrames = 0;
static int sBits = 16;
static int sMono = 0;

static Thread sWorker = NULL;
static LightEvent sFreeWake; /* a buffer went free: the worker may fill it */
static volatile int sRun = 0;
static volatile u32 sBaseFrame = 0;   /* frame number at the card position */
static volatile u32 sReadFrame = 0;   /* frames made since the seek */
static volatile int sEof = 0;
static volatile int sSeekFrame = -1;
static volatile int sVolume = 7;      /* 0 to 10 */
static volatile int sPaused = 0;      /* the reader pressed A */
static volatile int sSusp = 0;        /* the console slept */
static int sPrimed = 0;               /* the first buffers are queued */
static int sDspUp = 0;
static C2D_TextBuf sText = NULL;

static u32 rd32(const unsigned char *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
	       ((u32)p[3] << 24);
}

static u16 rd16(const unsigned char *p)
{
	return (u16)((u16)p[0] | ((u16)p[1] << 8));
}

/* Read the WAV header. Returns 0 when the file is PCM that the DSP can
 * play. The file is left at the first sound byte. */
static int wav_header(FILE *f, u32 *start, u32 *bytes, u32 *rate,
		      int *channels, int *bits)
{
	unsigned char h[16];
	unsigned char fmt[40];
	int haveFmt = 0;
	u32 fmtLen = 0;
	u32 dataStart = 0;
	u32 dataBytes = 0;

	if (fseek(f, 0, SEEK_END) != 0)
		return -1;
	{
		long size = ftell(f);

		if (size < 44)
			return -1;
	}
	if (fseek(f, 0, SEEK_SET) != 0)
		return -1;
	if (fread(h, 1, 12, f) != 12)
		return -1;
	if (memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0)
		return -1;
	for (;;) {
		u32 len;
		char id[5];

		if (fread(h, 1, 8, f) != 8)
			break;
		memcpy(id, h, 4);
		id[4] = 0;
		len = rd32(h + 4);
		if (memcmp(id, "fmt ", 4) == 0) {
			u32 n = len < sizeof(fmt) ? len : (u32)sizeof(fmt);

			if (fread(fmt, 1, n, f) != n || n < 16)
				return -1;
			if (len > n && fseek(f, (long)(len - n), SEEK_CUR) != 0)
				return -1;
			haveFmt = 1;
			fmtLen = n;
		} else if (memcmp(id, "data", 4) == 0) {
			long here = ftell(f);

			if (here < 0)
				return -1;
			dataStart = (u32)here;
			dataBytes = len;
			break;
		} else {
			if (fseek(f, (long)len + (len & 1u), SEEK_CUR) != 0)
				break;
		}
	}
	if (!haveFmt || dataStart == 0 || dataBytes == 0)
		return -1;

	{
		u16 tag = rd16(fmt);
		u16 ch = rd16(fmt + 2);
		u32 r = rd32(fmt + 4);
		int b = rd16(fmt + 14);

		if (tag == 0xFFFE && fmtLen >= 28 && rd16(fmt + 24) == 1)
			tag = 1; /* WAVE_FORMAT_EXTENSIBLE with PCM inside */
		if (tag != 1)
			return -1;
		if (ch != 1 && ch != 2)
			return -1;
		if (r < 4000 || r > 48000)
			return -1;
		if (b != 8 && b != 16)
			return -1;
		*channels = ch;
		*bits = b;
		*rate = r;
	}
	/* Put the file at the first sound byte for the worker. */
	if (fseek(f, (long)dataStart, SEEK_SET) != 0)
		return -1;
	*start = dataStart;
	*bytes = dataBytes;
	return 0;
}

/* Turn n frames of the file into stereo 16 bit samples. */
static void convert(const unsigned char *in, u16 *out, u32 n)
{
	u32 i;

	if (sBits == 16) {
		for (i = 0; i < n; i++) {
			const unsigned char *s = in + i * sBytesFrame;
			s16 l = (s16)((u16)s[0] | ((u16)s[1] << 8));
			s16 r = sMono ? l :
				(s16)((u16)s[2] | ((u16)s[3] << 8));

			out[i * A_CH] = (u16)l;
			out[i * A_CH + 1] = (u16)r;
		}
	} else {
		for (i = 0; i < n; i++) {
			const unsigned char *s = in + i * sBytesFrame;
			u16 l = (u16)(((int)s[0] - 128) * 256);
			u16 r = sMono ? l : (u16)(((int)s[1] - 128) * 256);

			out[i * A_CH] = l;
			out[i * A_CH + 1] = r;
		}
	}
}

static u32 read_frames(u16 *out, u32 frames)
{
	unsigned char tmp[4096];
	u32 got = 0;

	while (got < frames) {
		u32 want = frames - got;
		u32 done = sBaseFrame + sReadFrame + got; /* the absolute frame */
		u64 pos = (u64)done * sBytesFrame;
		u32 left = (pos < sDataBytes) ? (u32)(sDataBytes - pos) : 0;
		size_t n;

		if (left < sBytesFrame)
			break; /* the data chunk ends here, not the file */
		if (want * sBytesFrame > left)
			want = left / sBytesFrame;
		if (want * sBytesFrame > sizeof(tmp))
			want = (u32)(sizeof(tmp) / sBytesFrame);
		n = fread(tmp, 1, want * sBytesFrame, sFile);
		if (n == 0)
			break;
		n /= sBytesFrame;
		convert(tmp, out + got * A_CH, (u32)n);
		got += (u32)n;
		if (n < want)
			break;
	}
	return got;
}

static void worker_main(void *arg)
{
	(void)arg;
	while (sRun) {
		int i;
		int did = 0;

		if (sSeekFrame >= 0) {
			u32 target = (u32)sSeekFrame;

			if (fseek(sFile, (long)(sDataStart + target * sBytesFrame),
				  SEEK_SET) != 0)
				sEof = 1;
			sBaseFrame = target;
			sReadFrame = 0;
			sEof = 0;
			sSeekFrame = -1;
		}
		for (i = 0; i < A_BUFS && sRun; i++) {
			ABuf *b = &sBuf[i];
			u32 got;

			if (!b->free || b->ready || sEof)
				continue;
			got = read_frames(b->pcm, A_FRAMES);
			b->frames = got;
			if (got == 0) {
				sEof = 1;
				break;
			}
			sReadFrame += got;
			b->ready = 1;
			did = 1;
			if (got < A_FRAMES) {
				sEof = 1;
				break;
			}
		}
		if (!did) {
			int again = 0;

			/* A buffer may have gone free while this loop ran. Clear
			 * the event first, look again, then wait: a signal after
			 * the look wakes the wait at once. The timeout is a net,
			 * so a lost signal cannot stop the sound. */
			LightEvent_Clear(&sFreeWake);
			for (i = 0; i < A_BUFS && sRun; i++) {
				ABuf *b = &sBuf[i];

				if (b->free && !b->ready && !sEof) {
					again = 1;
					break;
				}
			}
			if (!again && sRun)
				LightEvent_WaitTimeout(&sFreeWake,
						       200 * 1000 * 1000LL);
		}
	}
}

static void draw_text(const char *s, float x, float y, float scale, u32 color)
{
	C2D_Text t;

	if (!s || !*s || !sText)
		return;
	C2D_TextParse(&t, sText, s);
	C2D_TextOptimize(&t);
	C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, scale, scale, color);
}

static void stop_dsp(void)
{
	if (sDspUp) {
		ndspChnWaveBufClear(A_CHN);
		ndspExit();
		sDspUp = 0;
	}
}

/* The sleep hook stops the sound before the console sleeps and starts it
 * again after the wake up. A reader pause stays a pause. */
void audio_suspend(int on)
{
	sSusp = on;
	if (!sDspUp)
		return;
	if (on) {
		ndspChnSetPaused(A_CHN, true);
		ndspSetMasterVol(0.0f);
	} else {
		ndspSetMasterVol((float)sVolume / 10.0f);
		ndspChnSetPaused(A_CHN, sPaused ? true : false);
	}
}

static int start_dsp(void)
{
	Result rc;

	rc = ndspInit();
	if (R_FAILED(rc))
		return -1;
	sDspUp = 1;
	ndspSetOutputMode(NDSP_OUTPUT_STEREO);
	ndspChnSetInterp(A_CHN, NDSP_INTERP_LINEAR);
	ndspChnSetFormat(A_CHN, NDSP_FORMAT_STEREO_PCM16);
	ndspChnSetRate(A_CHN, (float)sRate);
	ndspSetMasterVol((float)sVolume / 10.0f);
	ndspChnSetPaused(A_CHN, false);
	return 0;
}

/* At the end of the run: the sound ring goes back to linear RAM. */
void audio_exit(void)
{
	int i;

	for (i = 0; i < A_BUFS; i++) {
		if (sBuf[i].pcm) {
			linearFree(sBuf[i].pcm);
			sBuf[i].pcm = NULL;
		}
	}
}

int audio_play(const char *path, const char *title, C3D_RenderTarget *top,
	       C3D_RenderTarget *bot)
{
	char line[200];
	int result = 0;
	int i;
	int channels = 2;
	int bits = 16;
	u32 rate = 44100;
	u32 start = 0;
	u32 bytes = 0;

	if (!path || !top || !bot)
		return -3;
	sFile = fopen(path, "rb");
	if (!sFile)
		return -3;
	if (wav_header(sFile, &start, &bytes, &rate, &channels, &bits) != 0) {
		fclose(sFile);
		sFile = NULL;
		return -1;
	}
	sDataStart = start;
	sDataBytes = bytes;
	sBits = bits;
	sMono = (channels == 1);
	sBytesFrame = (u32)(channels * (bits / 8));
	sRate = rate;
	/* The DSP channel takes the file's own rate. A rate that no file can
	 * have is played at 44100, so the mixer never gets a rate it can not
	 * use and the buffer timing stays right. */
	if (sRate < 8000 || sRate > 48000)
		sRate = 44100;
	sTotalFrames = sDataBytes / sBytesFrame;

	if (start_dsp() != 0) {
		fclose(sFile);
		sFile = NULL;
		return -2;
	}

	sText = C2D_TextBufNew(2048);
	if (!sText) {
		stop_dsp();
		fclose(sFile);
		sFile = NULL;
		return -3;
	}

	/* The ring stays in linear RAM for the session. An alloc and a free
	 * of eight blocks at each play churns the linear heap, and the pool
	 * of textures lives in the same heap. */
	for (i = 0; i < A_BUFS; i++) {
		ABuf *b = &sBuf[i];

		if (!b->pcm) {
			b->pcm = (u16 *)linearMemAlign(A_FRAMES * A_CH * sizeof(u16), 0x40);
			if (!b->pcm) {
				stop_dsp();
				C2D_TextBufDelete(sText);
				sText = NULL;
				fclose(sFile);
				sFile = NULL;
				return -3;
			}
			memset(b->pcm, 0, A_FRAMES * A_CH * sizeof(u16));
		}
		memset(&b->wb, 0, sizeof(b->wb));
		b->wb.data_vaddr = b->pcm;
		b->wb.nsamples = 0;
		b->frames = 0;
		b->free = 1;
		b->ready = 0;
	}

	sBaseFrame = 0;
	sReadFrame = 0;
	sEof = 0;
	sSeekFrame = -1;
	sPrimed = 0;
	sPaused = 0;
	sSusp = 0;
	sRun = 1;
	LightEvent_Init(&sFreeWake, RESET_ONESHOT);
	/* The worker has a 4 KiB read buffer and a small conversion frame;
	 * 16 KiB leaves room for the stdio call chain on top. */
	sWorker = threadCreate(worker_main, NULL, 16 * 1024, 0x34, -2, false);
	if (!sWorker) {
		sRun = 0;
		stop_dsp();
		C2D_TextBufDelete(sText);
		sText = NULL;
		fclose(sFile);
		sFile = NULL;
		return -3;
	}

	int pausedDrawn = 0; /* the paused screen is on the glass */
	int lastState = -1;

	for (;;) {
		u32 posFrame;
		u32 pending = 0;
		int queued = 0;
		int done = 0;
		float frac;
		u32 secs, tsecs;
		u32 down;
		int state;

		hidScanInput();
		down = hidKeysDown();
		if (!aptMainLoop()) {
			result = 1;
			break;
		}
		if (down & KEY_B) {
			result = 1;
			break;
		}
		if (down) {
			/* a key press changes the screen: draw it again */
			pausedDrawn = 0;
			lastState = -1;
		}
		if (down & KEY_A) {
			sPaused = !sPaused;
			ndspChnSetPaused(A_CHN, (sPaused || sSusp) ? true : false);
		}
		if (down & (KEY_UP | KEY_DOWN)) {
			if (down & KEY_UP)
				sVolume++;
			else
				sVolume--;
			if (sVolume < 0)
				sVolume = 0;
			if (sVolume > 10)
				sVolume = 10;
			ndspSetMasterVol((float)sVolume / 10.0f);
		}

		for (i = 0; i < A_BUFS; i++) {
			ABuf *b = &sBuf[i];

			if (!sPrimed)
				break; /* the first buffers wait, see below */
			if (b->ready && (b->wb.status == NDSP_WBUF_FREE ||
					 b->wb.status == NDSP_WBUF_DONE)) {
				DSP_FlushDataCache(b->pcm,
						   b->frames * A_CH * sizeof(u16));
				b->wb.nsamples = b->frames * A_CH;
				b->free = 0; /* the DSP owns it now, before it is queued */
				b->ready = 0;
				ndspChnWaveBufAdd(A_CHN, &b->wb);
			}
		}
		{
			int readyN = 0;

			for (i = 0; i < A_BUFS; i++)
				if (sBuf[i].ready)
					readyN++;
			if (!sPrimed && (readyN >= A_PRIME || sEof))
				sPrimed = 1;
		}
		{
			int freed = 0;

			for (i = 0; i < A_BUFS; i++) {
				ABuf *b = &sBuf[i];

				if (b->wb.status == NDSP_WBUF_QUEUED ||
				    b->wb.status == NDSP_WBUF_PLAYING) {
					pending += b->frames;
					queued = 1;
				}
				if (!b->ready && (b->wb.status == NDSP_WBUF_DONE ||
						  b->wb.status == NDSP_WBUF_FREE) &&
				    !b->free) {
					b->free = 1;
					freed = 1;
				}
			}
			if (freed)
				LightEvent_Signal(&sFreeWake);
		}

		posFrame = sBaseFrame + sReadFrame;
		posFrame = (posFrame > pending) ? posFrame - pending : 0;
		if (posFrame > sTotalFrames)
			posFrame = sTotalFrames;
		frac = sTotalFrames ? (float)posFrame / (float)sTotalFrames : 0.0f;
		secs = posFrame / (sRate ? sRate : 1);
		tsecs = sTotalFrames / (sRate ? sRate : 1);

		if (down & (KEY_LEFT | KEY_RIGHT)) {
			u32 step = sRate * 10u;
			u32 want = (down & KEY_RIGHT) ? posFrame + step
						      : (posFrame > step ?
							 posFrame - step : 0);

			if (want > sTotalFrames)
				want = sTotalFrames;
			/* let go of the queued sound, then start again there */
			ndspChnWaveBufClear(A_CHN);
			for (i = 0; i < A_BUFS; i++) {
				sBuf[i].ready = 0;
				sBuf[i].free = 1;
			}
			sSeekFrame = (int)want;
			LightEvent_Signal(&sFreeWake); /* the worker seeks */
			sPrimed = 0; /* fill up again before the sound starts */
			posFrame = want;
			frac = sTotalFrames ?
				(float)posFrame / (float)sTotalFrames : 0.0f;
			secs = posFrame / (sRate ? sRate : 1);
		}

		if (sEof && !queued && sSeekFrame < 0) {
			int still = 0;

			for (i = 0; i < A_BUFS; i++)
				if (sBuf[i].ready)
					still = 1;
			if (!still) {
				done = 1;
				result = 0;
			}
		}

		/* A paused screen does not change: draw it once, not every
		 * 16 ms, and keep the frames for the next state. */
		state = (sPrimed << 1) | sEof;
		if (!sPaused || !pausedDrawn || state != lastState) {
			C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
			C2D_TextBufClear(sText);
			C2D_TargetClear(top, C_BG);
			C2D_SceneBegin(top);
			draw_text(title ? title : "", 8.0f, 10.0f, 0.5f, C_TEXT);
			snprintf(line, sizeof(line), "%lu:%02lu / %lu:%02lu",
				 (unsigned long)(secs / 60), (unsigned long)(secs % 60),
				 (unsigned long)(tsecs / 60), (unsigned long)(tsecs % 60));
			draw_text(line, 8.0f, 42.0f, 0.6f, C_TEXT);
			draw_text(!sPrimed || (!sEof && !queued) ?
				   "Buffering ..." :
				   (done ? "The end" :
				    (sPaused ? "Paused" : "Playing")),
				  8.0f, 70.0f, 0.55f, sPaused ? C_BAR : C_DIM);
			C2D_DrawRectSolid(8.0f, 104.0f, 0.1f, TOP_W - 16.0f, 10.0f,
					  C_BG2);
			C2D_DrawRectSolid(8.0f, 104.0f, 0.2f,
					  (TOP_W - 16.0f) * frac, 10.0f, C_BAR);
			snprintf(line, sizeof(line), "%lu Hz, %s, PCM16, %lu KiB",
				 (unsigned long)sRate, sMono ? "mono" : "stereo",
				 (unsigned long)((sTotalFrames * 4u) / 1024u));
			draw_text(line, 8.0f, 126.0f, 0.45f, C_DIM);
			draw_text("The DSP plays these samples from a ring of buffers.",
				  8.0f, 148.0f, 0.45f, C_DIM);

			C2D_TargetClear(bot, C_BG2);
			C2D_SceneBegin(bot);
			draw_text("A pause   B stop", 8.0f, 10.0f, 0.5f, C_TEXT);
			draw_text("LEFT / RIGHT jump 10 seconds", 8.0f, 36.0f, 0.5f,
				  C_TEXT);
			snprintf(line, sizeof(line), "UP / DOWN volume: %d of 10",
				 sVolume);
			draw_text(line, 8.0f, 62.0f, 0.5f, C_TEXT);
			C2D_DrawRectSolid(8.0f, 96.0f, 0.1f, 288.0f, 8.0f, C_BG);
			C2D_DrawRectSolid(8.0f, 96.0f, 0.2f, 288.0f * (sVolume / 10.0f),
					  8.0f, C_BAR);
			C3D_FrameEnd(0);
			pausedDrawn = sPaused;
			lastState = state;
		}

		if (done)
			break;
		svcSleepThread(16000000LL);
	}

	sRun = 0;
	LightEvent_Signal(&sFreeWake);
	if (sWorker) {
		threadJoin(sWorker, U64_MAX);
		threadFree(sWorker);
		sWorker = NULL;
	}
	/* the DSP must let go of the buffers before they go back */
	stop_dsp();
	/* the ring stays for the next play (see audio_play); audio_exit()
	 * gives it back at the end of the run */
	if (sText) {
		C2D_TextBufDelete(sText);
		sText = NULL;
	}
	if (sFile) {
		fclose(sFile);
		sFile = NULL;
	}
	return result;
}
