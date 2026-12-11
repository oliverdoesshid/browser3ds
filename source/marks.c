/* marks.c - bookmarks and visit history in small text files.
 *
 * bookmarks: one "title<TAB>url" line per entry, oldest first.
 * history:   one "url" line per visit, newest first.
 *
 * Both files are read and rewritten one line at a time, so a full list
 * needs no large block of memory and no heap at all. Both hold at most
 * 200 entries.
 */
#include "marks.h"

#include <stdio.h>
#include <string.h>

#include "url.h"

/* Visits wait in this small ring of RAM strings and go to the card in one
 * write after a quiet moment. A page that the reader leaves at once costs
 * no card write at all. */
#define HIST_PEND_MAX 8
#define HIST_PEND_URL 512

static char sPend[HIST_PEND_MAX][HIST_PEND_URL];
static int sPendN;
static char sPendPath[96];

int hist_pending(void)
{
	return sPendN;
}

void hist_clear(void)
{
	sPendN = 0;
	sPendPath[0] = 0;
}

static void pend_drop_oldest(void)
{
	memmove(sPend[0], sPend[1], sizeof(sPend[0]) * (HIST_PEND_MAX - 1));
	sPendN--;
}

static int scheme_is(const char *u, const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		char a = u[i];

		if (!a)
			return 0;
		if (a >= 'A' && a <= 'Z')
			a += (char)('a' - 'A');
		if (a != s[i])
			return 0;
	}
	return 1;
}

int marks_is_web(const char *url)
{
	if (!url)
		return 0;
	return scheme_is(url, "http://", 7) || scheme_is(url, "https://", 8);
}

/* Escape & < > " for HTML text and attribute values. */
static size_t esc(const char *s, char *out, size_t outSize)
{
	static const char plain[] = "&<>\"";
	static const char *entity[] = { "&amp;", "&lt;", "&gt;", "&quot;" };
	size_t o = 0;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	for (; s && *s && o + 1 < outSize; s++) {
		const char *hit = strchr(plain, *s);
		if (hit) {
			const char *rep = entity[hit - plain];
			size_t k = strlen(rep);
			if (o + k >= outSize)
				break;
			memcpy(out + o, rep, k);
			o += k;
		} else {
			out[o++] = *s;
		}
	}
	out[o] = 0;
	return o;
}

/* Split a "title<TAB>url" line. Returns 1 when it holds a usable entry. */
static int split_entry(char *line, char **title, char **url)
{
	char *tab;
	size_t n;

	tab = strrchr(line, '\t');
	if (!tab)
		return 0;
	*tab = 0;
	n = strlen(tab + 1);
	while (n > 0 && (tab[n] == '\n' || tab[n] == '\r'))
		tab[n--] = 0;
	*title = line;
	*url = tab + 1;
	return (*url)[0] != 0;
}

int marks_has(const char *path, const char *url)
{
	FILE *f;
	char line[768];
	char *title;
	char *entry;

	if (!marks_is_web(url) || !path)
		return 0;
	f = fopen(path, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		if (split_entry(line, &title, &entry) && strcmp(entry, url) == 0) {
			fclose(f);
			return 1;
		}
	}
	fclose(f);
	return 0;
}

int marks_save(const char *path, const char *title, const char *url)
{
	FILE *f;
	FILE *tmp;
	char line[768];
	char tmppath[256];
	char clean[MARKS_TITLE_MAX + 1];
	char *entry;
	char *name;
	size_t o = 0;
	size_t i;
	int count = 0;
	int skip = 0;

	if (!marks_is_web(url) || !path)
		return 0;
	if (!title || !title[0])
		title = url;
	/* one line per entry: flatten tabs and line breaks out of the title */
	for (i = 0; title[i] && o < sizeof(clean) - 1; i++) {
		char c = title[i];
		if (c == '\t' || c == '\n' || c == '\r')
			c = ' ';
		clean[o++] = c;
	}
	clean[o] = 0;

	f = fopen(path, "r");
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			count++;
			if (split_entry(line, &name, &entry) && strcmp(entry, url) == 0) {
				fclose(f);
				return 0; /* already saved */
			}
		}
		fclose(f);
	}
	if (count < MARKS_MAX_ENTRIES) {
		f = fopen(path, "a");
		if (!f)
			return -1;
		fprintf(f, "%s\t%s\n", clean, url);
		fclose(f);
		return 1;
	}
	/* full: rewrite the file without its oldest entry */
	snprintf(tmppath, sizeof(tmppath), "%s.tmp", path);
	tmp = fopen(tmppath, "w");
	f = fopen(path, "r");
	if (!tmp || !f) {
		if (tmp)
			fclose(tmp);
		if (f)
			fclose(f);
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		if (!skip) {
			skip = 1; /* drop the oldest entry */
			continue;
		}
		fputs(line, tmp);
	}
	fprintf(tmp, "%s\t%s\n", clean, url);
	fclose(f);
	fclose(tmp);
	remove(path);
	rename(tmppath, path);
	return 1;
}

/* 1 when a bookmarks file line holds exactly url. Reads only: the line
 * stays whole, so kept lines go back to the rewrite unchanged. */
static int line_has_url(const char *line, const char *url)
{
	const char *tab;
	size_t have;
	size_t want;

	if (!line || !url || !url[0])
		return 0;
	tab = strrchr(line, '\t');
	if (!tab)
		return 0;
	tab++;
	want = strlen(url);
	have = strcspn(tab, "\r\n");
	return have == want && strncmp(tab, url, want) == 0;
}

int marks_remove(const char *path, const char *url)
{
	FILE *f;
	FILE *tmp;
	char line[768];
	char tmppath[256];
	int found = 0;

	if (!marks_is_web(url) || !path)
		return 0;
	f = fopen(path, "r");
	if (!f)
		return 0;
	snprintf(tmppath, sizeof(tmppath), "%s.tmp", path);
	tmp = fopen(tmppath, "w");
	if (!tmp) {
		fclose(f);
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		/* compare without cutting: split_entry ends the line,
		 * which would corrupt the kept lines in the rewrite */
		if (!found && line_has_url(line, url)) {
			found = 1; /* drop this one line */
			continue;
		}
		fputs(line, tmp);
	}
	fclose(f);
	fclose(tmp);
	if (!found) {
		remove(tmppath);
		return 0;
	}
	remove(path);
	if (rename(tmppath, path) != 0)
		return -1;
	return 1;
}

/* A line parser for list_file: sets title (may be "") and url, 1 to keep. */
typedef int (*line_fn)(char *line, char **title, char **url);

static int parse_marks(char *line, char **title, char **url)
{
	if (!split_entry(line, title, url) || !marks_is_web(*url))
		return 0;
	if (!(*title)[0])
		*title = *url;
	return 1;
}

static int parse_hist(char *line, char **title, char **url)
{
	line[strcspn(line, "\r\n")] = 0;
	if (!marks_is_web(line))
		return 0;
	*title = line;
	*url = line;
	return 1;
}

/* A raw address must fit the 512 byte decode buffer of the delete
 * handler, and the full delete href must fit a ~511 byte page link. */
#define DEL_URL_MAX  400
#define DEL_HREF_MAX 450

/* Shared core behind marks_list and hist_list. When delPrefix is set,
 * each item gets a "del" link to delPrefix + encoded url. */
static int list_file(const char *path, char *out, size_t outSize,
		     int maxShow, line_fn parse, const char *delPrefix)
{
	FILE *f;
	char line[768];
	char eu[1024];
	char et[512];
	char enc[1024];
	char extra[512];
	char *title;
	char *url;
	size_t o = 0;
	size_t preLen;
	int shown = 0;
	int total = 0;
	int full = 0;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	if (!path || maxShow <= 0 || !parse)
		return 0;
	preLen = (delPrefix && delPrefix[0]) ? strlen(delPrefix) : 0;
	f = fopen(path, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		int n;
		total++;
		if (shown >= maxShow || full)
			continue;
		if (!parse(line, &title, &url))
			continue;
		esc(url, eu, sizeof(eu));
		esc(title, et, sizeof(et));
		extra[0] = 0;
		if (preLen > 0 && strlen(url) < DEL_URL_MAX) {
			/* a very long address can not ride back in a link:
			 * show those entries with no del link instead of
			 * a dead one */
			url_encode_component(url, enc, sizeof(enc));
			if (strlen(enc) + preLen < DEL_HREF_MAX)
				snprintf(extra, sizeof(extra),
				 " [<a href=\"%s%s\">del</a>]",
				 delPrefix, enc);
		}
		n = snprintf(out + o, outSize - o,
			     "<li><a href=\"%s\">%s</a>%s</li>",
			     eu, et, extra);
		if (n < 0 || (size_t)n >= outSize - o) {
			full = 1; /* out of room: keep counting only */
			continue;
		}
		o += (size_t)n;
		shown++;
	}
	fclose(f);
	if (total > shown) {
		snprintf(out + o, outSize - o,
			 "<li>... and %d more</li>", total - shown);
	}
	return total;
}

int marks_list(const char *path, char *out, size_t outSize, int maxShow)
{
	return list_file(path, out, outSize, maxShow, parse_marks,
			 MARKS_DEL_PREFIX);
}

void hist_add(const char *path, const char *url)
{
	if (!marks_is_web(url) || !path)
		return;
	/* a visit for another file first sends the waits home */
	if (sPendN > 0 && strcmp(sPendPath, path) != 0)
		hist_flush(sPendPath);
	snprintf(sPendPath, sizeof(sPendPath), "%s", path);
	/* the newest visit sits at the end; a repeat right away added nothing */
	if (sPendN > 0 && strcmp(sPend[sPendN - 1], url) == 0)
		return;
	if (sPendN == HIST_PEND_MAX)
		pend_drop_oldest();
	snprintf(sPend[sPendN], HIST_PEND_URL, "%s", url);
	sPendN++;
}

int hist_flush(const char *path)
{
	FILE *old;
	FILE *tmp;
	char line[768];
	char tmppath[256];
	int kept = 0;
	int ok = 1;
	int i;
	int j;

	if (!path || sPendN <= 0)
		return 0;
	if (sPendPath[0] && strcmp(sPendPath, path) != 0)
		path = sPendPath; /* the file the waiting visits belong to */
	snprintf(tmppath, sizeof(tmppath), "%s.tmp", path);
	tmp = fopen(tmppath, "w");
	if (!tmp)
		return -1;
	/* newest first, one line for each page */
	for (i = sPendN - 1; i >= 0 && ok; i--) {
		int dup = 0;

		for (j = i + 1; j < sPendN; j++) {
			if (strcmp(sPend[i], sPend[j]) == 0) {
				dup = 1;
				break;
			}
		}
		if (dup)
			continue;
		if (fprintf(tmp, "%s\n", sPend[i]) < 0)
			ok = 0;
		kept++;
	}
	old = fopen(path, "r");
	if (old) {
		while (ok && kept < MARKS_MAX_ENTRIES &&
		       fgets(line, sizeof(line), old)) {
			line[strcspn(line, "\r\n")] = 0;
			if (!line[0])
				continue;
			for (j = 0; j < sPendN; j++) {
				if (strcmp(line, sPend[j]) == 0)
					break;
			}
			if (j < sPendN)
				continue; /* already on the card or waiting */
			if (fprintf(tmp, "%s\n", line) < 0)
				ok = 0;
			else
				kept++;
		}
		fclose(old);
	}
	if (fclose(tmp) != 0)
		ok = 0;
	if (!ok) {
		remove(tmppath);
		return -1; /* the visits stay in RAM and wait for the next try */
	}
	remove(path);
	if (rename(tmppath, path) != 0) {
		remove(tmppath);
		return -1;
	}
	hist_clear();
	return 1;
}

int hist_list(const char *path, char *out, size_t outSize, int maxShow)
{
	return list_file(path, out, outSize, maxShow, parse_hist, NULL);
}
