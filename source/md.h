/*
 * md.h - Markdown to HTML, for the cloud reader.
 *
 * r.jina.ai answers with Markdown. The layout engine reads HTML, so the
 * answer goes through this small converter first: headings, lists, links,
 * pictures, code, quotes and tables become the blocks the engine knows.
 */
#ifndef BROWSER3DS_MD_H
#define BROWSER3DS_MD_H

#include <stddef.h>

/* 1: reader text keeps its pictures, 0: the ![alt](url) tags are dropped.
 * Dropping them saves layout items and RAM in text mode; a reader answer
 * is about the words. The default is 0. */
void md_set_images(int on);

/* Convert the Markdown in md (len bytes) to an HTML string. Returns a
 * pointer and its length, or NULL when the text holds an error answer
 * instead of a page. The buffer is kept for the next answer: it stays
 * valid until the next call. Two answers do not need two buffers. */
char *md_to_html(const char *md, size_t len, size_t *outLen);

/* Give the scratch buffers back. Call it at the end of the run. */
void md_free(void);

/* Convert the file inPath to the HTML file outPath.
 * Returns 0 on success, -1 when a file can not be read or written, and
 * 2 when the cloud reader sent an error message instead of a page. */
int md_to_html_file(const char *inPath, const char *outPath);

#endif
