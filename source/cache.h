/*
 * cache.h - the disk cache on the SD card.
 *
 * Two kinds of data come back to this cache: page bodies of small pages,
 * and pictures already fitted to the screen. A repeat visit or Back then
 * reads a file instead of the network. The cache has a size limit and
 * drops the entry used longest ago. The settings page can empty it.
 */
#ifndef BROWSER3DS_CACHE_H
#define BROWSER3DS_CACHE_H

#include <stddef.h>

#define CACHE_DIR "sdmc:/3ds/browser3ds/cache"
/* A body or a picture bigger than this is not worth a second copy. */
#define CACHE_ENTRY_MAX ((size_t)1024 * 1024)
/* How long a page in the cache may stand in for the network. Back and
 * Forward may use an older copy. */
#define CACHE_PAGE_FRESH 900     /* 15 minutes */
#define CACHE_PAGE_BACK_FRESH 604800L /* 7 days */
/* The whole folder stays under this size. */
#define CACHE_MAX_BYTES ((size_t)24 * 1024 * 1024)

/* Make the folder and read the index. Returns 0 when the cache works. */
int cache_init(void);
/* Write the index back and forget the entries. */
void cache_exit(void);

/* The path of a cached key, or NULL. The entry becomes the newest. */
const char *cache_get(const char *key);

/* 1 when the entry exists and is not older than maxAge seconds. */
int cache_fresh(const char *key, long maxAge);

/* Copy a file or a block of memory into the cache. Returns 0 on success. */
int cache_put_file(const char *key, const char *srcPath);
int cache_put_mem(const char *key, const void *data, size_t len);

/* A cached block in a malloc'd buffer, or NULL when there is no entry. */
void *cache_read_mem(const char *key, size_t *len);

/* Remove every entry. */
void cache_clear(void);

/* Bytes and entries in the cache. */
size_t cache_bytes(void);
int cache_count(void);

#endif
