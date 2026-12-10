/*
 * text.h - bytes to text: UTF-8, HTML entities, page charsets.
 */
#ifndef BROWSER3DS_TEXT_H
#define BROWSER3DS_TEXT_H

#include <stddef.h>

/* Return a malloc'd UTF-8 copy of a document. Latin-1 and Windows-1252 pages
 * are converted, UTF-8 pages are copied unchanged. Free() the result. */
char *text_to_utf8(const char *src, size_t len, const char *contentType);

/* 1 when the page uses a single byte Western charset. contentType may be
 * empty; then the head of the page is asked for a meta charset. */
int text_page_is_latin1(const char *contentType, const char *head, size_t headLen);

/* Decode one part of a page. latin1 converts bytes over 0x7F, first drops a
 * UTF-8 byte order mark. Free() the result. */
char *text_decode_chunk(const char *src, size_t len, int latin1, int first);

/* Decode one &...; entity at s. Writes UTF-8 to out, sets the bytes used. */
int text_entity(const char *s, size_t n, size_t *used, char *out, size_t outSize);

/* Decode every entity in a zero terminated string, in place. */
void text_entity_decode_inplace(char *s);

/* Case insensitive helpers. */
int text_starts_ci(const char *s, const char *prefix);
char *text_find_ci(const char *hay, size_t hlen, const char *needle);

/* Index just after the next needle...'>' pair, or n. */
size_t text_skip_past(const char *h, size_t n, size_t from, const char *needle);

/* Length in bytes of the UTF-8 character that starts with this byte. */
int text_utf8_len(unsigned char c);

#endif
