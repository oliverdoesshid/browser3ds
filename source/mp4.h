/*
 * mp4.h - read the video track of an MP4 file.
 *
 * YouTube sends fragmented-free MP4 files with the index first ("faststart"),
 * so one small read of the header is enough to walk the samples. This module
 * has no 3DS dependency.
 *
 * Only what a player needs: the picture size, the H.264 parameter sets, the
 * frame time and one access unit at a time, as an Annex B byte stream.
 */
#ifndef BROWSER3DS_MP4_H
#define BROWSER3DS_MP4_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
	FILE *f;
	uint32_t width;        /* picture width in pixels */
	uint32_t height;
	uint32_t timescale;    /* ticks per second of the video track */
	uint32_t duration;     /* track length in ticks */
	uint32_t frameTicks;   /* ticks of one frame, 0 when it varies */
	uint32_t sampleCount;
	uint32_t maxSample;    /* bytes of the biggest sample */
	uint32_t nalLenSize;   /* 1-4: bytes of the length before each NAL */
	uint32_t *sizes;       /* sampleCount entries */
	uint64_t *offsets;     /* sampleCount entries, file position */
	uint8_t *keys;         /* 1 when the sample is a key frame */
	uint64_t readPos;      /* file position after the last sample read */
	unsigned char *sps;    /* sequence parameter set, without prefix */
	uint32_t spsLen;
	unsigned char *pps;
	uint32_t ppsLen;
	int hasAudio;         /* 1 when the file has a sound track */
	int audioAac;         /* 1 when that track is AAC (mp4a) */
	int audioPcm;         /* 1 when it is PCM (lpcm, sowt, twos) */
} Mp4;

/* Open the file and read its video track. Returns 0 on success, and one of
 * MP4_ERR_* otherwise. */
#define MP4_ERR_OPEN     -1
#define MP4_ERR_FORMAT   -2
#define MP4_ERR_NOVIDEO  -3
#define MP4_ERR_MEMORY   -4
#define MP4_ERR_TOOBIG   -5
int mp4_open(Mp4 *m, const char *path);

void mp4_close(Mp4 *m);

/* Copy sample i into buf. Returns its byte count, or -1 on a read error. */
long mp4_sample(Mp4 *m, uint32_t i, unsigned char *buf, size_t cap);

/* Turn one length prefixed sample into Annex B (00 00 01 before each NAL).
 * Returns the new length, or -1 when out is too small. */
long mp4_annexb(const unsigned char *in, size_t n, unsigned nalLen,
		unsigned char *out, size_t cap);

/* 1 when sample i starts a group the decoder can start from. */
int mp4_is_key(const Mp4 *m, uint32_t i);

/* First sample at or after the time in milliseconds. */
uint32_t mp4_sample_at(const Mp4 *m, uint32_t ms);

/* Milliseconds from the file start to sample i. */
uint32_t mp4_sample_ms(const Mp4 *m, uint32_t i);

#endif
