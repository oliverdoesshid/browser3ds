/*
 * url.h - resolve and clean up links found on a page.
 */
#ifndef BROWSER3DS_URL_H
#define BROWSER3DS_URL_H

#include <stddef.h>

/* Turn a possibly relative href into an absolute, percent encoded URL.
 * Returns 0 when it is not a followable http(s) link, or when the result
 * does not fit in outSize. A "#section" href keeps the base page. */
int url_resolve(const char *base, const char *href, char *out, size_t outSize);

/* Copy url without its "#section" part. Returns 0 when it does not fit. */
int url_without_fragment(const char *url, char *out, size_t outSize);

/* Copy the "#section" part of url, percent decoded.
 * Returns 0 when url has no '#'. */
int url_fragment(const char *url, char *out, size_t outSize);

#endif
