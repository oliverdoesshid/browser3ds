/* saved.c - offline copies of loaded pages in small files.
 *
 * index: one "url<TAB>title<TAB>file" line per entry, oldest first.
 * copies: one page-<id>.html file per entry in the saved dir.
 *
 * The index is rewritten through a .tmp file, like the bookmarks.
 * Ids only grow, so a deleted entry never collides with a new file.
 */
#include "saved.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "marks.h"
#include "url.h"

/* A kept copy must fit the 512 byte buffers of the open handler,
 * and its del href must fit a ~511 byte page link. */
#define DEL_URL_MAX  400
#define DEL_HREF_MAX 450

/* Split an index line into url, title and file. Returns 1 when usable. */
static int split_saved(char *line, char **url, char **title, char **file)
{
	char *t1;
	char *t2;

	t1 = strchr(line, '\t');
	if (!t1)
		return 0;
	*t1 = 0;
	t2 = strchr(t1 + 1, '\t');
	if (!t2)
		return 0;
	*t2 = 0;
	*url = line;
	*title = t1 + 1;
	*file = t2 + 1;
	(*file)[strcspn(*file, "\r\n")] = 0;
	if (!marks_is_web(*url) || !(*file)[0])
		return 0;
	if (!(*title)[0])
		*title = *url;
	return 1;
}

/* Copy one file to another in 8 KB parts. Returns 0 on success. */
static int copy_file(const char *src, const char *dst)
{
	FILE *in;
	FILE *out;
	/* 64 KB a read: a saved page copies in a few big steps, not many
	 * small ones */
	static char buf[64 * 1024];
	size_t n;

	in = fopen(src, "rb");
	if (!in)
		return -1;
	out = fopen(dst, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			fclose(in);
			fclose(out);
			return -1;
		}
	}
	fclose(in);
	if (fclose(out) != 0)
		return -1;
	return 0;
}

int saved_has(const char *indexPath, const char *url)
{
	FILE *f;
	char line[768];
	char *eu;
	char *et;
	char *ef;

	if (!marks_is_web(url) || !indexPath)
		return 0;
	f = fopen(indexPath, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		if (split_saved(line, &eu, &et, &ef) && strcmp(eu, url) == 0) {
			fclose(f);
			return 1;
		}
	}
	fclose(f);
	return 0;
}

int saved_file(const char *indexPath, const char *dir, const char *url,
	       char *out, size_t outSize)
{
	FILE *f;
	char line[768];
	char *eu;
	char *et;
	char *ef;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	if (!marks_is_web(url) || !indexPath || !dir)
		return 0;
	f = fopen(indexPath, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		if (split_saved(line, &eu, &et, &ef) && strcmp(eu, url) == 0) {
			int w = snprintf(out, outSize, "%s/%s", dir, ef);

			fclose(f);
			return w > 0 && (size_t)w < outSize;
		}
	}
	fclose(f);
	return 0;
}

int saved_save(const char *indexPath, const char *dir, const char *title,
	       const char *url, const char *srcPath)
{
	FILE *f;
	FILE *tmp;
	char line[768];
	char tmppath[256];
	char clean[SAVED_TITLE_MAX + 1];
	char dst[256];
	char file[32];
	char *eu;
	char *et;
	char *ef;
	struct stat st;
	size_t o = 0;
	size_t i;
	int count = 0;
	int maxId = 0;
	int updating = 0;

	if (!marks_is_web(url) || !indexPath || !dir || !srcPath)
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

	if (stat(srcPath, &st) != 0)
		return -1;
	if ((size_t)st.st_size > SAVED_MAX_BYTES)
		return -3;

#ifdef _WIN32
	mkdir(dir);
#else
	mkdir(dir, 0777);
#endif

	f = fopen(indexPath, "r");
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			int id = 0;

			count++;
			if (split_saved(line, &eu, &et, &ef)) {
				if (strcmp(eu, url) == 0)
					updating = 1;
				if (sscanf(ef, "page-%d.html", &id) == 1 && id > maxId)
					maxId = id;
			}
		}
		fclose(f);
	}
	if (!updating && count >= SAVED_MAX_PAGES)
		return -2;

	if (updating) {
		/* reuse the file of the kept entry */
		f = fopen(indexPath, "r");
		if (!f)
			return -1;
		file[0] = 0;
		while (fgets(line, sizeof(line), f)) {
			if (split_saved(line, &eu, &et, &ef) && strcmp(eu, url) == 0) {
				snprintf(file, sizeof(file), "%s", ef);
				break;
			}
		}
		fclose(f);
		if (!file[0])
			return -1;
	} else {
		snprintf(file, sizeof(file), "page-%d.html", maxId + 1);
	}
	snprintf(dst, sizeof(dst), "%s/%s", dir, file);

	/* the shown page may itself be the kept copy: then only the title changes */
	if (strcmp(srcPath, dst) != 0 && copy_file(srcPath, dst) != 0)
		return -1;

	snprintf(tmppath, sizeof(tmppath), "%s.tmp", indexPath);
	tmp = fopen(tmppath, "w");
	if (!tmp)
		return -1;
	f = fopen(indexPath, "r");
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			/* parse a copy: split_saved cuts the line, so the kept
			 * lines stay whole for the rewrite */
			char probe[768];
			char *pu;
			char *pt;
			char *pf;

			snprintf(probe, sizeof(probe), "%s", line);
			if (split_saved(probe, &pu, &pt, &pf) && strcmp(pu, url) == 0) {
				fprintf(tmp, "%s\t%s\t%s\n", url, clean, file);
			} else {
				fputs(line, tmp);
			}
		}
		fclose(f);
	}
	if (!updating)
		fprintf(tmp, "%s\t%s\t%s\n", url, clean, file);
	fclose(tmp);
	remove(indexPath);
	if (rename(tmppath, indexPath) != 0)
		return -1;
	return updating ? 2 : 1;
}

int saved_remove(const char *indexPath, const char *dir, const char *url)
{
	FILE *f;
	FILE *tmp;
	char line[768];
	char tmppath[256];
	int found = 0;

	if (!marks_is_web(url) || !indexPath || !dir)
		return 0;
	f = fopen(indexPath, "r");
	if (!f)
		return 0;
	snprintf(tmppath, sizeof(tmppath), "%s.tmp", indexPath);
	tmp = fopen(tmppath, "w");
	if (!tmp) {
		fclose(f);
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		/* compare without cutting: split_saved ends the line,
		 * which would corrupt the kept lines in the rewrite */
		char probe[768];
		char *pu;
		char *pt;
		char *pf;

		snprintf(probe, sizeof(probe), "%s", line);
		if (!found && split_saved(probe, &pu, &pt, &pf) &&
		    strcmp(pu, url) == 0) {
			char gone[256];

			found = 1; /* drop this one line */
			snprintf(gone, sizeof(gone), "%s/%s", dir, pf);
			remove(gone);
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
	remove(indexPath);
	if (rename(tmppath, indexPath) != 0)
		return -1;
	return 1;
}

int saved_clear(const char *indexPath, const char *dir)
{
	FILE *f;
	char line[768];
	char *eu;
	char *et;
	char *ef;
	int n = 0;

	if (!indexPath || !dir)
		return -1;
	f = fopen(indexPath, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		if (split_saved(line, &eu, &et, &ef)) {
			char gone[256];

			snprintf(gone, sizeof(gone), "%s/%s", dir, ef);
			remove(gone);
			n++;
		}
	}
	fclose(f);
	remove(indexPath);
	return n;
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

int saved_list(const char *indexPath, const char *dir, char *out,
               size_t outSize, int maxShow)
{
	FILE *f;
	char line[768];
	char eu[1024];
	char et[512];
	char enc[1024];
	char extra[512];
	char sizeTxt[48];
	char *url;
	char *title;
	char *file;
	size_t o = 0;
	size_t preLen;
	int shown = 0;
	int total = 0;
	int full = 0;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	if (!indexPath || maxShow <= 0)
		return 0;
	preLen = strlen(SAVED_OPEN_PREFIX);
	f = fopen(indexPath, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		int n;

		total++;
		if (shown >= maxShow || full)
			continue;
		if (!split_saved(line, &url, &title, &file))
			continue;
		esc(url, eu, sizeof(eu));
		esc(title, et, sizeof(et));
				extra[0] = 0;
		url_encode_component(url, enc, sizeof(enc));
		if (strlen(url) < DEL_URL_MAX && strlen(enc) + preLen < DEL_HREF_MAX) {
			int m = snprintf(extra, sizeof(extra),
					 " [<a href=\"%s%s\">del</a>]",
				 SAVED_DEL_PREFIX, enc);

			if (m < 0 || (size_t)m >= sizeof(extra))
				extra[0] = 0;
		}
		sizeTxt[0] = 0;
		if (dir && dir[0]) {
			char fp[640];
			struct stat st;

			snprintf(fp, sizeof(fp), "%s/%s", dir, file);
			if (stat(fp, &st) == 0) {
				if (st.st_size >= 1024 * 1024)
					snprintf(sizeTxt, sizeof(sizeTxt),
						 " (%llu MiB)",
						 (unsigned long long)(st.st_size / (1024 * 1024)));
				else
					snprintf(sizeTxt, sizeof(sizeTxt),
						 " (%llu KiB)",
						 (unsigned long long)((st.st_size + 1023) / 1024));
			}
		}
		n = snprintf(out + o, outSize - o,
			     "<li><a href=\"%s%s\">%s</a>%s%s</li>",
			     SAVED_OPEN_PREFIX, enc, et, sizeTxt, extra);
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
