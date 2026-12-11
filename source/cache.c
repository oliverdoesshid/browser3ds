/*
 * cache.c - the disk cache.
 *
 * Every entry is one file, named after a hash of its key. An index file
 * keeps the size, the last use and the time of writing of each entry, so
 * the cache survives a restart, can tell a fresh entry from an old one,
 * and can drop the entry used longest ago when it grows too big.
 */
#include <3ds.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "cache.h"

#define CACHE_ENTRIES 192

typedef struct {
	uint64_t hash;   /* the key */
	uint32_t size;   /* bytes on the card */
	uint32_t tick;   /* the last use: bigger is newer */
	uint32_t stamp;  /* when the entry was written, in seconds */
} Entry;

static Entry sEnt[CACHE_ENTRIES];
static int sCount;
static size_t sBytes;
static uint32_t sTick;
static int sReady;
/* the path of the last cache_get() */
static char sRet[96];

/* A 64 bit hash of the key text. Two different keys almost never share
 * one, and the file name stays short. */
static uint64_t key_hash(const char *s)
{
	uint64_t h = 1469598103934665603ULL;

	for (; s && *s; s++)
		h = (h ^ (unsigned char)*s) * 1099511628211ULL;
	return h;
}

static void entry_path(uint64_t h, char *out, size_t cap)
{
	snprintf(out, cap, CACHE_DIR "/c%016llx.bin", (unsigned long long)h);
}

static int find(uint64_t h)
{
	int i;

	for (i = 0; i < sCount; i++) {
		if (sEnt[i].hash == h)
			return i;
	}
	return -1;
}

/* The index goes to a temp file first: a card that fills up or a run that
 * is cut leaves the old index in place, never half a file. */
static void write_index(void)
{
	FILE *f;
	int i;
	int ok = 1;

	if (!sReady)
		return;
	f = fopen(CACHE_DIR "/index.tmp", "wb");
	if (!f)
		return;
	for (i = 0; i < sCount; i++)
		if (fprintf(f, "%016llx %u %u %u\n", (unsigned long long)sEnt[i].hash,
			    (unsigned)sEnt[i].size, (unsigned)sEnt[i].tick,
			    (unsigned)sEnt[i].stamp) < 0)
			ok = 0;
	if (fclose(f) != 0)
		ok = 0;
	if (!ok) {
		remove(CACHE_DIR "/index.tmp");
		return;
	}
	remove(CACHE_DIR "/index.txt");
	if (rename(CACHE_DIR "/index.tmp", CACHE_DIR "/index.txt") != 0)
		remove(CACHE_DIR "/index.tmp");
}

static void drop_entry(int i)
{
	char path[96];

	if (i < 0 || i >= sCount)
		return;
	entry_path(sEnt[i].hash, path, sizeof(path));
	remove(path);
	sBytes -= sEnt[i].size;
	if (i != sCount - 1)
		sEnt[i] = sEnt[sCount - 1];
	sCount--;
}

/* Drop the entry used longest ago until the folder fits again. The last
 * entry goes too when it alone is over the cap: the cap is strict. */
static void prune(void)
{
	while (sBytes > CACHE_MAX_BYTES && sCount > 0) {
		int i;
		int old = 0;

		for (i = 1; i < sCount; i++) {
			if (sEnt[i].tick < sEnt[old].tick)
				old = i;
		}
		drop_entry(old);
	}
}

/* Put a written file into the index. */
static void settle(uint64_t h, uint32_t size)
{
	int i = find(h);

	if (i >= 0) {
		sBytes -= sEnt[i].size;
	} else {
		if (sCount >= CACHE_ENTRIES) {
			int old = 0;
			int k;

			for (k = 1; k < sCount; k++) {
				if (sEnt[k].tick < sEnt[old].tick)
					old = k;
			}
			drop_entry(old);
		}
		i = sCount++;
		sEnt[i].hash = h;
	}
	sEnt[i].size = size;
	sEnt[i].tick = ++sTick;
	sEnt[i].stamp = (uint32_t)time(NULL);
	sBytes += size;
	prune();
	write_index();
}

int cache_init(void)
{
	FILE *f;
	unsigned long long h;
	unsigned size, tick, stamp;
	int got = 0;

	mkdir(CACHE_DIR, 0777);
	sCount = 0;
	sBytes = 0;
	sTick = 0;
	sReady = 1;

	f = fopen(CACHE_DIR "/index.txt", "r");
	if (!f)
		return 0;
	while (fscanf(f, "%llx %u %u %u", &h, &size, &tick, &stamp) == 4) {
		char path[96];
		struct stat st;

		if (sCount >= CACHE_ENTRIES)
			break;
		entry_path(h, path, sizeof(path));
		if (stat(path, &st) != 0 || (uint32_t)st.st_size != size)
			continue; /* the file went away: forget the line */
		sEnt[sCount].hash = h;
		sEnt[sCount].size = size;
		sEnt[sCount].tick = tick;
		sEnt[sCount].stamp = stamp;
		sCount++;
		sBytes += size;
		if (tick > sTick)
			sTick = tick;
		got = 1;
	}
	fclose(f);
	if (got)
		prune();
	/* a file that the index lost is not reachable: remove it */
	{
		DIR *d = opendir(CACHE_DIR);

		if (d) {
			struct dirent *e;

			while ((e = readdir(d)) != NULL) {
				unsigned long long h;
				char path[160];

				/* a write that was cut leaves a temp file: it is
				 * never an entry, so it always goes */
				if (strstr(e->d_name, ".tmp")) {
					snprintf(path, sizeof(path),
						 CACHE_DIR "/%.120s", e->d_name);
					remove(path);
					continue;
				}
				if (e->d_name[0] != 'c' ||
				    sscanf(e->d_name, "c%16llx.bin", &h) != 1)
					continue;
				if (find((uint64_t)h) >= 0)
					continue;
				snprintf(path, sizeof(path),
					 CACHE_DIR "/%.120s", e->d_name);
				remove(path);
			}
			closedir(d);
		}
	}
	return 0;
}

void cache_exit(void)
{
	write_index();
	sCount = 0;
	sBytes = 0;
	sReady = 0;
}

const char *cache_get(const char *key)
{
	int i = find(key_hash(key));

	if (i < 0)
		return NULL;
	sEnt[i].tick = ++sTick;
	entry_path(sEnt[i].hash, sRet, sizeof(sRet));
	return sRet;
}

/* 1 when the entry exists and is not older than maxAge seconds.
 *
 * The clock of a console may be unset, and the emulator starts it at zero
 * and jumps to the real time later. A stamp before the year 2001, or a
 * time that runs backwards, says nothing about the age, so such a copy
 * counts as fresh: the reader clears the cache by hand if needed. */
int cache_fresh(const char *key, long maxAge)
{
	int i = find(key_hash(key));
	uint32_t now;

	if (i < 0)
		return 0;
	now = (uint32_t)time(NULL);
	if (now < 1000000000UL || sEnt[i].stamp < 1000000000UL ||
	    sEnt[i].stamp > now)
		return 1;
	return (now - sEnt[i].stamp) <= (uint32_t)maxAge;
}

/* The whole entry in a malloc'd buffer, for the callers that want bytes. */
void *cache_read_mem(const char *key, size_t *len)
{
	const char *path = cache_get(key);
	FILE *f;
	long size;
	void *buf;

	if (len)
		*len = 0;
	if (!path)
		return NULL;
	f = fopen(path, "rb");
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	size = ftell(f);
	if (size <= 0 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)size);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, (size_t)size, f) != (size_t)size) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	if (len)
		*len = (size_t)size;
	return buf;
}

/* Copy a file into the cache. Returns 0 on success. */
int cache_put_file(const char *key, const char *srcPath)
{
	struct stat st;
	FILE *in;
	FILE *out;
	char path[96];
	/* static: 64 KB would overflow the worker's stack */
	static char buf[64 * 1024];
	size_t n;
	uint64_t h;

	char tmp[112];

	if (!sReady || !key || !srcPath || stat(srcPath, &st) != 0)
		return -1;
	if (st.st_size <= 0 || (size_t)st.st_size > CACHE_ENTRY_MAX ||
	    (size_t)st.st_size > CACHE_MAX_BYTES)
		return -1;
	h = key_hash(key);
	entry_path(h, path, sizeof(path));
	if (strcmp(path, srcPath) == 0)
		return 0;
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	in = fopen(srcPath, "rb");
	if (!in)
		return -1;
	out = fopen(tmp, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			fclose(in);
			fclose(out);
			remove(tmp);
			return -1;
		}
	}
	fclose(in);
	if (fclose(out) != 0) {
		remove(tmp);
		return -1;
	}
	remove(path);
	if (rename(tmp, path) != 0) {
		remove(tmp);
		return -1;
	}
	settle(h, (uint32_t)st.st_size);
	return 0;
}

int cache_put_mem(const char *key, const void *data, size_t len)
{
	uint64_t h;
	char path[96];
	char tmp[112];
	FILE *out;

	if (!sReady || !key || !data || len == 0 || len > CACHE_ENTRY_MAX ||
	    len > CACHE_MAX_BYTES)
		return -1;
	h = key_hash(key);
	entry_path(h, path, sizeof(path));
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	out = fopen(tmp, "wb");
	if (!out)
		return -1;
	if (fwrite(data, 1, len, out) != len) {
		fclose(out);
		remove(tmp);
		return -1;
	}
	if (fclose(out) != 0) {
		remove(tmp);
		return -1;
	}
	remove(path);
	if (rename(tmp, path) != 0) {
		remove(tmp);
		return -1;
	}
	settle(h, (uint32_t)len);
	return 0;
}

void cache_clear(void)
{
	DIR *d;

	if (!sReady)
		return;
	while (sCount > 0)
		drop_entry(sCount - 1);
	write_index();
	/* files that the index lost stay behind: remove them all */
	d = opendir(CACHE_DIR);
	if (d) {
		struct dirent *e;

		while ((e = readdir(d)) != NULL) {
			if (strncmp(e->d_name, "c", 1) == 0 &&
			    strstr(e->d_name, ".bin")) {
				char path[160];

				snprintf(path, sizeof(path), CACHE_DIR "/%.120s",
					 e->d_name);
				remove(path);
			}
		}
		closedir(d);
	}
	sTick = 0;
}

size_t cache_bytes(void)
{
	return sBytes;
}

int cache_count(void)
{
	return sCount;
}
