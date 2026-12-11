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
 * Returns 0 when url has no '#'.*/
int url_fragment(const char *url, char *out, size_t outSize);

/* 1 when url points at a video or audio file (by its extension). */
int url_is_media(const char *url);

/* A safe file name for saving url: the last path part, cut at '?' and '#',
 * with unsafe characters as '_'. Falls back to "download" or "file". */
void url_media_filename(const char *url, char *out, size_t outSize);

/* Percent-encode a string so it can ride inside an about: link query.
 * Letters, digits and - _ . ~ stay, all else becomes %XX. */
void url_encode_component(const char *s, char *out, size_t outSize);

/* Undo url_encode_component. Returns 0 when nothing was written. */
int url_decode_component(const char *s, char *out, size_t outSize);

#endif
