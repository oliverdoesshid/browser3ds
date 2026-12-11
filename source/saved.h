/* saved.h - offline copies of loaded pages.
 *
 * The index is one "url<TAB>title<TAB>file" line per entry, oldest first.
 * Each copy is one page file in the saved dir. Nothing stays in RAM:
 * every call reads or rewrites files, one line at a time.
 * At most SAVED_MAX_PAGES entries.
 */
#ifndef BROWSER3DS_SAVED_H
#define BROWSER3DS_SAVED_H

#include <stddef.h>

#define SAVED_MAX_PAGES 50
#define SAVED_TITLE_MAX 80

/* Links on the about:saved page. */
#define SAVED_OPEN_PREFIX "about:saved-open?url="
#define SAVED_DEL_PREFIX  "about:saved-del?url="

/* A copy bigger than this is refused, so one huge page can not fill the card. */
#define SAVED_MAX_BYTES ((size_t)12 * 1024 * 1024)

/* Store srcPath (a downloaded page file) as the offline copy of url.
 * Returns 1 when stored, 2 when the stored copy was refreshed,
 * 0 when the address is not a web page, -1 when a file fails,
 * -2 when the list is full, -3 when the page is too big to keep. */
int saved_save(const char *indexPath, const char *dir, const char *title,
	       const char *url, const char *srcPath);

/* 1 when an offline copy of url is kept. */
int saved_has(const char *indexPath, const char *url);

/* Write the file path of the kept copy of url into out. Returns 1 on success. */
int saved_file(const char *indexPath, const char *dir, const char *url,
	       char *out, size_t outSize);

/* Drop one copy by exact URL, file and index line. Returns 1 when removed,
 * 0 when not found, -1 when the index can not be rewritten. */
int saved_remove(const char *indexPath, const char *dir, const char *url);

/* Drop every copy and the index. Returns the dropped count, or -1 on failure. */
int saved_clear(const char *indexPath, const char *dir);

/* Write up to maxShow entries as <li> items into out. Each item links the
 * title to its offline copy and adds a del link. Returns the total count. */
int saved_list(const char *indexPath, const char *dir, char *out,
               size_t outSize, int maxShow);

#endif
