/* marks.h - bookmarks and visit history, kept in small text files.
 *
 * Nothing stays in RAM: every call reads or rewrites a file, one line at
 * a time. Both files hold at most 200 entries.
 */
#ifndef MARKS_H
#define MARKS_H

#include <stddef.h>

#define MARKS_MAX_ENTRIES 200
#define MARKS_TITLE_MAX  80

/* Delete link prefix on the bookmarks page: entry + encoded url. */
#define MARKS_DEL_PREFIX "about:bookmarks-del?url="

/* 1 for an http(s) address (any letter case), 0 otherwise. */
int marks_is_web(const char *url);

/* Save one bookmark (http/https only). Returns 1 when saved, 0 when the
 * address is not a web page, already saved, or the list is full, and
 * -1 when the file can not be written. */
int marks_save(const char *path, const char *title, const char *url);

/* Returns 1 when the address is already bookmarked. */
int marks_has(const char *path, const char *url);

/* Remove one bookmark by exact URL. Returns 1 when removed,
 * 0 when not found, -1 when the file can not be rewritten. */
int marks_remove(const char *path, const char *url);

/* Write up to maxShow entries as <li> items into out. Returns the total
 * entry count (0 when the file is missing or empty). */
int marks_list(const char *path, char *out, size_t outSize, int maxShow);

/* Record one visit (http/https only), newest first. Keeps the newest 200.
 * The visit waits in a small RAM ring: hist_flush() writes it to the card
 * in one go, after a quiet moment, instead of on every page. A repeat of
 * the latest visit is skipped. */
void hist_add(const char *path, const char *url);

/* Write the visits that wait in RAM to their file, newest first, one line
 * each, at most 200 entries. Returns 1 when they went to the card, 0 when
 * nothing was waiting, -1 on a write error (the visits stay and wait for
 * the next try). */
int hist_flush(const char *path);

/* 1 when visits wait for the card write. */
int hist_pending(void);

/* Drop the visits that wait: the reader cleared the history. */
void hist_clear(void);

/* Write up to maxShow visits as <li> items into out, newest first.
 * Returns the total visit count. */
int hist_list(const char *path, char *out, size_t outSize, int maxShow);

#endif
