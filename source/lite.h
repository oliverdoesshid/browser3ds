/*
 * lite.h - open a heavy site on its light version.
 */
#ifndef BROWSER3DS_LITE_H
#define BROWSER3DS_LITE_H

#include <stddef.h>

/* Rewrite a known heavy address to its light version, for example
 * reddit.com to old.reddit.com. Returns 1 when out holds a new address. */
int lite_rewrite(const char *url, char *out, size_t outSize);

/* Rewrite a light address back to the full site, for example
 * old.reddit.com to www.reddit.com. Returns 1 when out changed. */
int lite_full(const char *url, char *out, size_t outSize);

#endif
