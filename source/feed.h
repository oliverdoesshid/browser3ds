/*
 * feed.h - read an RSS or Atom feed and make a page of it.
 */
#ifndef BROWSER3DS_FEED_H
#define BROWSER3DS_FEED_H

#include <stddef.h>

/* 1 when the file starts like an RSS, Atom or RDF feed. */
int feed_file_is_feed(const char *path);

/* Build a page of HTML from a feed file. The caller frees the answer.
 * Returns NULL when the file cannot be read. */
char *feed_page_html(const char *path, const char *contentType);

/* 1 when the page holds a feed link (<link rel="alternate" type="...rss+xml">)
 * and its absolute address fits in out. */
int feed_find_link(const char *path, const char *baseUrl, char *out, size_t outSize);

#endif
