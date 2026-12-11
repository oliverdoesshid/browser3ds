/*
 * mp4.c - read the video track of an MP4 file. See mp4.h.
 */
#include "mp4.h"

#include <stdlib.h>
#include <string.h>

#define MOOV_MAX   (32u * 1024u * 1024u)
#define SAMPLE_MAX (4000000u)

static uint32_t rd32(const unsigned char *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t rd64(const unsigned char *p)
{
	return ((uint64_t)rd32(p) << 32) | (uint64_t)rd32(p + 4);
}

static uint16_t rd16(const unsigned char *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

/* Find the first child box of the given type. Returns 1 with its body. */
static int box_find(const unsigned char *p, const unsigned char *end,
		    const char *type, const unsigned char **body, uint32_t *len)
{
	while (p && end && p + 8 <= end) {
		uint64_t sz = rd32(p);
		uint32_t hdr = 8;

		if (sz == 1) {
			if (p + 16 > end)
				return 0;
			sz = rd64(p + 8);
			hdr = 16;
		} else if (sz == 0) {
			sz = (uint64_t)(end - p);
		}
		if (sz < hdr || (uint64_t)(end - p) < sz)
			return 0;
		if (memcmp(p + 4, type, 4) == 0) {
			*body = p + hdr;
			*len = (uint32_t)(sz - hdr);
			return 1;
		}
		p += sz;
	}
	return 0;
}

/* Walk the children of a box, calling back for each "trak". */
static int parse_avcc(const unsigned char *p, uint32_t n, Mp4 *m)
{
	uint32_t o;
	uint32_t l;
	int i;
	int nsps;
	int npps;

	if (n < 7)
		return 0;
	m->nalLenSize = (uint32_t)(p[4] & 3) + 1;
	nsps = p[5] & 0x1f;
	if (nsps < 1)
		return 0;
	o = 6;
	for (i = 0; i < nsps; i++) {
		if (o + 2 > n)
			return 0;
		l = rd16(p + o);
		o += 2;
		if (l == 0 || o + l > n)
			return 0;
		if (i == 0) {
			m->sps = (unsigned char *)malloc(l);
			if (!m->sps)
				return 0;
			memcpy(m->sps, p + o, l);
			m->spsLen = l;
		}
		o += l;
	}
	if (o >= n)
		return 0;
	npps = p[o++];
	if (npps < 1 || o + 2 > n)
		return 0;
	l = rd16(p + o);
	o += 2;
	if (l == 0 || o + l > n)
		return 0;
	m->pps = (unsigned char *)malloc(l);
	if (!m->pps)
		return 0;
	memcpy(m->pps, p + o, l);
	m->ppsLen = l;
	return 1;
}

/* The stsd entry of a video track: picture size, H.264 parameters. */
static int parse_stsd(const unsigned char *p, uint32_t n, Mp4 *m)
{
	uint32_t count;
	uint32_t o = 8; /* version, flags, entry count */

	if (n < 16)
		return 0;
	count = rd32(p + 4);
	if (count == 0)
		return 0;
	while (o + 8 <= n) {
		uint32_t sz = rd32(p + o);
		const unsigned char *e;
		const unsigned char *b;
		uint32_t bl;

		if (sz < 16 || o + sz > n)
			return 0;
		e = p + o;
		if (memcmp(e + 4, "avc1", 4) != 0 && memcmp(e + 4, "avc3", 4) != 0) {
			o += sz;
			continue;
		}
		if (sz < 86)
			return 0;
		m->width = rd16(e + 32);
		m->height = rd16(e + 34);
		/* the fixed part of a video sample entry is 86 bytes */
		if (box_find(e + 86, e + sz, "avcC", &b, &bl) && bl > 0)
			return parse_avcc(b, bl, m);
		return 0;
	}
	return 0;
}

typedef struct {
	uint32_t first;  /* 1-based chunk number */
	uint32_t spc;    /* samples in each chunk from here */
} Stsc;

/* Note the sound track of this trak, without reading its samples.
 * A video trak is left to parse_trak. */
static void note_audio_track(const unsigned char *p, uint32_t n, Mp4 *m)
{
	const unsigned char *mdia, *hdlr, *minf, *stbl, *stsd;
	uint32_t l, mdiaLen, bLen, stblLen, stsdLen;

	if (m->hasAudio)
		return;
	if (!box_find(p, p + n, "mdia", &mdia, &mdiaLen))
		return;
	if (!box_find(mdia, mdia + mdiaLen, "hdlr", &hdlr, &l) || l < 12)
		return;
	if (memcmp(hdlr + 8, "soun", 4) != 0)
		return;
	m->hasAudio = 1;
	if (box_find(mdia, mdia + mdiaLen, "minf", &minf, &bLen) &&
	    box_find(minf, minf + bLen, "stbl", &stbl, &stblLen) &&
	    box_find(stbl, stbl + stblLen, "stsd", &stsd, &stsdLen) &&
	    stsdLen >= 16) {
		if (memcmp(stsd + 12, "mp4a", 4) == 0)
			m->audioAac = 1;
		else if (memcmp(stsd + 12, "lpcm", 4) == 0 ||
			 memcmp(stsd + 12, "sowt", 4) == 0 ||
			 memcmp(stsd + 12, "twos", 4) == 0)
			m->audioPcm = 1;
	}
}

static int parse_trak(const unsigned char *p, uint32_t n, Mp4 *m)
{
	const unsigned char *mdia, *mdhd, *hdlr, *minf, *stbl;
	uint32_t l, mdiaLen, stblLen, bLen;
	const unsigned char *stsd, *stts, *stsc, *stsz, *stco, *stss;
	uint32_t stsdLen = 0, sttsLen = 0, stscLen = 0, stszLen = 0;
	uint32_t stcoLen = 0, stssLen = 0;
	uint32_t i;
	int64_t written = 0;
	Stsc *sc = NULL;
	int scCount = 0;
	uint32_t sampleCount = 0;
	uint32_t uniform = 0;
	uint32_t chunkCount = 0;
	int wideOffsets = 0;
	int ok = 0;

	stsd = stts = stsc = stsz = stco = stss = NULL;

	if (!box_find(p, p + n, "mdia", &mdia, &mdiaLen))
		return 0;

	/* a video track says so in its handler */
	if (!box_find(mdia, mdia + mdiaLen, "hdlr", &hdlr, &l) || l < 12)
		return 0;
	if (memcmp(hdlr + 8, "vide", 4) != 0)
		return 0;

	if (box_find(mdia, mdia + mdiaLen, "mdhd", &mdhd, &l) && l >= 24) {
		if (mdhd[0] == 1 && l >= 32) {
			m->timescale = rd32(mdhd + 20);
			m->duration = (uint32_t)rd64(mdhd + 24);
		} else {
			m->timescale = rd32(mdhd + 12);
			m->duration = rd32(mdhd + 16);
		}
	}
	if (m->timescale == 0)
		m->timescale = 1000;
	if (!box_find(mdia, mdia + mdiaLen, "minf", &minf, &bLen))
		return 0;
	if (!box_find(minf, minf + bLen, "stbl", &stbl, &stblLen))
		return 0;

	if (box_find(stbl, stbl + stblLen, "stsd", &stsd, &stsdLen) &&
	    !parse_stsd(stsd, stsdLen, m))
		return 0;
	if (!m->sps || !m->pps || m->width == 0 || m->height == 0)
		return 0;

	/* frame time: the first stts entry is the common one */
	if (box_find(stbl, stbl + stblLen, "stts", &stts, &sttsLen) && sttsLen >= 16) {
		uint32_t entries = rd32(stts + 4);

		if (entries == 0 || sttsLen < 8 + entries * 8)
			return 0;
		m->frameTicks = rd32(stts + 12);
		for (i = 0; i < entries; i++)
			written += (int64_t)rd32(stts + 8 + i * 8) *
				   (int64_t)rd32(stts + 12 + i * 8);
		if (written > 0)
			m->duration = (uint32_t)written;
	}

	if (!box_find(stbl, stbl + stblLen, "stsz", &stsz, &stszLen) || stszLen < 12)
		return 0;
	uniform = rd32(stsz + 4);
	sampleCount = rd32(stsz + 8);
	if (sampleCount == 0 || sampleCount > SAMPLE_MAX)
		return 0;
	if (uniform == 0 && stszLen < 12 + sampleCount * 4)
		return 0;

	if (box_find(stbl, stbl + stblLen, "stco", &stco, &stcoLen) && stcoLen >= 8) {
		chunkCount = rd32(stco + 4);
		if (stcoLen < 8 + chunkCount * 4)
			return 0;
	} else if (box_find(stbl, stbl + stblLen, "co64", &stco, &stcoLen) && stcoLen >= 8) {
		chunkCount = rd32(stco + 4);
		wideOffsets = 1;
		if (stcoLen < 8 + chunkCount * 4 * 2)
			return 0;
	} else {
		return 0;
	}
	if (chunkCount == 0)
		return 0;

	if (!box_find(stbl, stbl + stblLen, "stsc", &stsc, &stscLen) || stscLen < 8)
		return 0;
	scCount = (int)rd32(stsc + 4);
	if (scCount <= 0 || stscLen < 8 + (uint32_t)scCount * 12)
		return 0;
	sc = (Stsc *)calloc((size_t)scCount, sizeof(Stsc));
	if (!sc)
		return 0;
	for (i = 0; i < (uint32_t)scCount; i++) {
		sc[i].first = rd32(stsc + 8 + i * 12);
		sc[i].spc = rd32(stsc + 12 + i * 12);
	}

	m->sizes = (uint32_t *)malloc((size_t)sampleCount * sizeof(uint32_t));
	m->offsets = (uint64_t *)malloc((size_t)sampleCount * sizeof(uint64_t));
	m->keys = (uint8_t *)malloc((size_t)sampleCount);
	if (!m->sizes || !m->offsets || !m->keys)
		goto out;

	m->maxSample = 0;
	for (i = 0; i < sampleCount; i++) {
		uint32_t s = uniform ? uniform : rd32(stsz + 12 + i * 4);

		if (s == 0 || s > 8u * 1024u * 1024u)
			goto out;
		m->sizes[i] = s;
		if (s > m->maxSample)
			m->maxSample = s;
	}
	m->sampleCount = sampleCount;

	/* place every sample: chunks hold runs of samples of known size */
	{
		uint32_t si = 0;
		uint32_t c;
		int e = 0;

		for (c = 0; c < chunkCount && si < sampleCount; c++) {
			uint64_t off = wideOffsets ? rd64(stco + 8 + (size_t)c * 8)
						   : (uint64_t)rd32(stco + 8 + (size_t)c * 4);
			uint32_t spc;
			uint32_t k;

			while (e + 1 < scCount && sc[e + 1].first <= c + 1)
				e++;
			spc = sc[e].spc;
			for (k = 0; k < spc && si < sampleCount; k++) {
				m->offsets[si] = off;
				off += m->sizes[si];
				si++;
			}
		}
		if (si != sampleCount)
			goto out;
	}

	/* every sample is a start point unless the file lists key frames */
	memset(m->keys, 1, (size_t)sampleCount);
	if (box_find(stbl, stbl + stblLen, "stss", &stss, &stssLen) && stssLen >= 8) {
		uint32_t count = rd32(stss + 4);

		if (stssLen < 8 + count * 4)
			goto out;
		memset(m->keys, 0, (size_t)sampleCount);
		for (i = 0; i < count; i++) {
			uint32_t s = rd32(stss + 8 + (size_t)i * 4);

			if (s >= 1 && s <= sampleCount)
				m->keys[s - 1] = 1;
		}
		/* a file with no listed key frame still plays from the start */
		if (count == 0)
			m->keys[0] = 1;
	}

	ok = 1;
out:
	free(sc);
	return ok;
}


int mp4_open(Mp4 *m, const char *path)
{
	unsigned char *buf = NULL;
	unsigned char hdr[16];
	uint32_t moovSize = 0;
	uint64_t fileSize;
	const unsigned char *p;
	const unsigned char *end;
	int found = 0;

	if (!m || !path)
		return MP4_ERR_OPEN;
	memset(m, 0, sizeof(*m));
	m->f = fopen(path, "rb");
	if (!m->f)
		return MP4_ERR_OPEN;
	/* 256 KB of read-ahead: the samples of a stream sit one after the
	 * other, so the next few frames are already in RAM when they are due */
	setvbuf(m->f, NULL, _IOFBF, 256 * 1024);

	if (fseek(m->f, 0, SEEK_END) != 0)
		goto fail;
	{
		long sz = ftell(m->f);

		if (sz <= 0)
			goto fail;
		fileSize = (uint64_t)sz;
	}

	/* walk the top level for the movie box */
	if (fseek(m->f, 0, SEEK_SET) != 0)
		goto fail;
	{
		uint64_t off = 0;

		while (off + 8 <= fileSize) {
			uint64_t sz;
			uint32_t hlen = 8;

			if (fseek(m->f, (long)off, SEEK_SET) != 0)
				goto fail;
			if (fread(hdr, 1, 8, m->f) != 8)
				goto fail;
			sz = rd32(hdr);
			if (sz == 1) {
				unsigned char big[8];

				if (fread(big, 1, 8, m->f) != 8)
					goto fail;
				sz = rd64(big);
				hlen = 16;
			} else if (sz == 0) {
				sz = fileSize - off;
			}
			if (sz < hlen || off + sz > fileSize)
				goto fail;
			if (memcmp(hdr + 4, "moov", 4) == 0) {
				if (sz - hlen > MOOV_MAX)
					goto fail;
				moovSize = (uint32_t)(sz - hlen);
				found = 1;
				off += hlen;
				break;
			}
			off += sz;
		}
	}
	if (!found || moovSize < 8)
		goto fail;

	buf = (unsigned char *)malloc(moovSize);
	if (!buf) {
		fclose(m->f);
		m->f = NULL;
		return MP4_ERR_MEMORY;
	}
	if (fread(buf, 1, moovSize, m->f) != moovSize)
		goto fail;

	/* the first video track wins */
	p = buf;
	end = buf + moovSize;
	while (p + 8 <= end) {
		uint64_t sz = rd32(p);
		uint32_t hlen = 8;

		if (sz == 1) {
			if (p + 16 > end)
				break;
			sz = rd64(p + 8);
			hlen = 16;
		} else if (sz == 0) {
			sz = (uint64_t)(end - p);
		}
		if (sz < hlen || (uint64_t)(end - p) < sz)
			break;
		if (memcmp(p + 4, "trak", 4) == 0) {
			note_audio_track(p + hlen, (uint32_t)(sz - hlen), m);
			if (found != 2 &&
			    parse_trak(p + hlen, (uint32_t)(sz - hlen), m))
				found = 2;
		}
		p += sz;
	}
	free(buf);
	if (found != 2) {
		mp4_close(m);
		return MP4_ERR_NOVIDEO;
	}
	if (m->frameTicks == 0 && m->duration > 0)
		m->frameTicks = m->duration / (m->sampleCount ? m->sampleCount : 1);
	if (m->nalLenSize < 1 || m->nalLenSize > 4)
		m->nalLenSize = 4;
	return 0;

fail:
	free(buf);
	mp4_close(m);
	return MP4_ERR_FORMAT;
}

void mp4_close(Mp4 *m)
{
	if (!m)
		return;
	free(m->sizes);
	free(m->offsets);
	free(m->keys);
	free(m->sps);
	free(m->pps);
	if (m->f)
		fclose(m->f);
	memset(m, 0, sizeof(*m));
}

long mp4_sample(Mp4 *m, uint32_t i, unsigned char *buf, size_t cap)
{
	uint32_t n;
	size_t got = 0;

	if (!m || !m->f || !buf || i >= m->sampleCount)
		return -1;
	n = m->sizes[i];
	if (n > cap)
		return -1;
	/* In order, the read pointer already sits on the sample: no seek,
	 * and the buffer that stdio read ahead stays in use. */
	if (m->offsets[i] != m->readPos) {
		if (fseek(m->f, (long)m->offsets[i], SEEK_SET) != 0)
			return -1;
	}
	/* A short read is not an error at once: the card may hand over less
	 * than asked. Keep asking until the unit is whole or the file ends,
	 * and leave the read pointer on the next byte either way. */
	while (got < n) {
		size_t r = fread(buf + got, 1, (size_t)n - got, m->f);

		if (r == 0)
			break;
		got += r;
	}
	m->readPos = m->offsets[i] + (uint32_t)got;
	if (got != n)
		return -1;
	return (long)n;
}

long mp4_annexb(const unsigned char *in, size_t n, unsigned nalLen,
		unsigned char *out, size_t cap)
{
	size_t i = 0;
	size_t o = 0;

	if (!in || !out || nalLen < 1 || nalLen > 4)
		return -1;
	while (i + nalLen <= n) {
		uint32_t len = 0;
		unsigned k;

		for (k = 0; k < nalLen; k++)
			len = (len << 8) | in[i + k];
		i += nalLen;
		if (len == 0)
			continue;
		if (i + len > n)
			return -1;
		if (o + 3 + len > cap)
			return -1;
		out[o++] = 0;
		out[o++] = 0;
		out[o++] = 1;
		memcpy(out + o, in + i, len);
		o += len;
		i += len;
	}
	if (o == 0)
		return -1;
	return (long)o;
}

int mp4_is_key(const Mp4 *m, uint32_t i)
{
	if (!m || i >= m->sampleCount)
		return 0;
	return m->keys[i] != 0;
}

uint32_t mp4_sample_ms(const Mp4 *m, uint32_t i)
{
	uint64_t ms;

	if (!m || m->timescale == 0)
		return 0;
	ms = (uint64_t)i * (uint64_t)m->frameTicks * 1000u / m->timescale;
	return (uint32_t)ms;
}

uint32_t mp4_sample_at(const Mp4 *m, uint32_t ms)
{
	uint64_t ticks;
	uint32_t s;

	if (!m || m->frameTicks == 0 || m->timescale == 0)
		return 0;
	ticks = (uint64_t)ms * m->timescale / 1000u;
	s = (uint32_t)(ticks / m->frameTicks);
	if (s >= m->sampleCount)
		s = m->sampleCount ? m->sampleCount - 1 : 0;
	return s;
}
