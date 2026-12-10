/*
 * block.h - optional adblocker.
 *
 * Basic blocks ad and tracker servers. Complete also cuts tracking tags
 * (utm_*, fbclid, gclid and friends) from the links that are opened.
 * This module has no 3DS dependency, so it also builds on a PC.
 */
#ifndef BROWSER3DS_BLOCK_H
#define BROWSER3DS_BLOCK_H

#include <stddef.h>

#define BLOCK_OFF      0
#define BLOCK_BASIC    1
#define BLOCK_COMPLETE 2

/* Read the mode (0-2) from a settings file. Returns 0 on success and leaves
 * mode untouched when the file is missing or broken. */
int block_load(const char *path, int *mode);

/* Write the mode (0-2) to a settings file. Returns 0 on success. */
int block_save(const char *path, int mode);

/* 1 when url points at a known ad or tracker server and the mode blocks. */
/* Mode 0 never blocks. */
int block_url_blocked(const char *url, int mode);

/* Copy url without its tracking query tags. Anything else stays untouched. */
void block_clean_url(const char *url, char *out, size_t outSize);

#endif
