#include "edit-internal.h"
#include "platform.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *copy_string(const char *value)
{
	size_t bytes = strlen(value) + 1;
	char *copy = malloc(bytes);
	if (copy)
		memcpy(copy, value, bytes);
	return copy;
}

bool editor_can_edit(struct editor *ed)
{
	if (ed->readonly) {
		snprintf(ed->message, sizeof(ed->message),
			 "Help is read-only (Esc closes it)");
		return false;
	}
	if (ed->view != VIEW_READING)
		return true;
	snprintf(ed->message, sizeof(ed->message),
		 "Reading view is read-only (:set view=normal to edit)");
	return false;
}

bool editor_reserve(struct editor *ed, size_t needed)
{
	if (needed <= ed->capacity)
		return true;
	size_t capacity = ed->capacity ? ed->capacity : 1024;
	while (capacity < needed) {
		if (capacity > SIZE_MAX / 2) {
			capacity = needed;
			break;
		}
		capacity *= 2;
	}
	char *text = realloc(ed->text, capacity);
	if (!text) {
		snprintf(ed->message, sizeof(ed->message), "Out of memory");
		return false;
	}
	ed->text = text;
	ed->capacity = capacity;
	return true;
}

void editor_compact(struct editor *ed)
{
	/* Halve until a quarter full, so the next growth is still a doubling away. */
	size_t capacity = ed->capacity;
	while (capacity > 1024 && ed->length + 1 <= capacity / 4)
		capacity /= 2;
	if (capacity == ed->capacity)
		return;
	char *text = realloc(ed->text, capacity);
	if (!text)
		return;
	ed->text = text;
	ed->capacity = capacity;
}

bool editor_open(struct editor *ed, const char *filename)
{
	ed->view = VIEW_NORMAL;
	ed->number = true;
	ed->wrapwidth = EDITOR_WRAPWIDTH;
	ed->viewport_rows = 24;
	ed->viewport_columns = 80;
	if (!editor_reserve(ed, 1))
		return false;
	ed->saved_hash = UINT64_C(14695981039346656037);
	ed->text[0] = '\0';
	if (!filename)
		return true;
	ed->filename = copy_string(filename);
	if (!ed->filename)
		return false;
	bool missing = false;
	FILE *file = platform_file_open_read(filename, &missing, ed->message,
					     sizeof(ed->message));
	if (!file)
		return missing;
	char block[4096];
	size_t count;
	while ((count = fread(block, 1, sizeof(block), file))) {
		if (memchr(block, '\0', count)) {
			snprintf(ed->message, sizeof(ed->message),
				 "Binary file contains NUL bytes");
			fclose(file);
			return false;
		}
		/* A page from someone else's notes folder can't take all the memory there is. */
		if (count > EDITOR_FILE_LIMIT - ed->length) {
			snprintf(ed->message, sizeof(ed->message),
				 "File is larger than %u MiB",
				 EDITOR_FILE_LIMIT >> 20);
			fclose(file);
			return false;
		}
		if (ed->length > SIZE_MAX - count - 1 ||
		    !editor_reserve(ed, ed->length + count + 1)) {
			fclose(file);
			return false;
		}
		memcpy(ed->text + ed->length, block, count);
		ed->length += count;
	}
	bool ok = !ferror(file);
	if (!ok)
		snprintf(ed->message, sizeof(ed->message), "Read: %s",
			 strerror(errno));
	fclose(file);
	if (ok) {
		const char *first = memchr(ed->text, '\n', ed->length);
		ed->crlf = first && first > ed->text && first[-1] == '\r';
		size_t output = 0;
		for (size_t input = 0; input < ed->length; ++input) {
			if (ed->text[input] == '\r' && input + 1 < ed->length &&
			    ed->text[input + 1] == '\n')
				continue;
			ed->text[output++] = ed->text[input];
		}
		ed->length = output;
	}
	ed->text[ed->length] = '\0';
	ed->saved_hash = editor_hash(ed);
	return ok;
}

void editor_destroy(struct editor *ed)
{
	editor_history_clear(ed);
	free(ed->lines.points);
	editor_register_release(ed->register_text);
	free(ed->dot);
	free(ed->replace_original);
	free(ed->dot_record);
	for (unsigned i = 0;
	     i < sizeof(ed->registers) / sizeof(ed->registers[0]); ++i)
		editor_register_release(ed->registers[i].text);
	for (unsigned i = 0; i < ed->history_count; ++i)
		free(ed->command_history[i]);
	free(ed->text);
	free(ed->filename);
}

size_t editor_next(const struct editor *ed, size_t pos)
{
	if (pos >= ed->length)
		return ed->length;
	++pos;
	while (pos < ed->length &&
	       ((unsigned char)ed->text[pos] & 0xc0) == 0x80)
		++pos;
	return pos;
}

size_t editor_previous(const struct editor *ed, size_t pos)
{
	if (!pos)
		return 0;
	--pos;
	while (pos && ((unsigned char)ed->text[pos] & 0xc0) == 0x80)
		--pos;
	return pos;
}

size_t editor_line_start(const struct editor *ed, size_t pos)
{
	while (pos && ed->text[pos - 1] != '\n')
		--pos;
	return pos;
}

size_t editor_line_end(const struct editor *ed, size_t pos)
{
	if (pos >= ed->length)
		return pos;
	const char *end = memchr(ed->text + pos, '\n', ed->length - pos);
	return end ? (size_t)(end - ed->text) : ed->length;
}

size_t editor_column(const struct editor *ed, size_t pos)
{
	size_t column = 0;
	for (size_t i = editor_line_start(ed, pos); i < pos;
	     i = editor_next(ed, i))
		column += ed->text[i] == '\t' ? 4 - column % 4 : 1;
	return column;
}

uint32_t editor_codepoint(const char *text, size_t length, size_t *offset)
{
	unsigned char c = (unsigned char)text[(*offset)++];
	if (c < 0x80)
		return c;
	unsigned count = c >= 0xf0 && c <= 0xf4 ? 3 :
			 c >= 0xe0 && c <= 0xef ? 2 :
			 c >= 0xc2 && c <= 0xdf ? 1 :
						  0;
	if (!count)
		return 0xfffd;
	uint32_t cp = c & ((1u << (6 - count)) - 1);
	for (unsigned i = 0; i < count; ++i) {
		if (*offset >= length ||
		    ((unsigned char)text[*offset] & 0xc0) != 0x80)
			return 0xfffd;
		cp = (cp << 6) | ((unsigned char)text[(*offset)++] & 0x3f);
	}
	if ((count == 1 && cp < 0x80) || (count == 2 && cp < 0x800) ||
	    (count == 3 && cp < 0x10000) || cp > 0x10ffff ||
	    (cp >= 0xd800 && cp <= 0xdfff))
		return 0xfffd;
	return cp;
}

bool editor_save(struct editor *ed, const char *filename)
{
	return editor_write(ed, filename, false);
}
bool editor_write(struct editor *ed, const char *filename, bool force)
{
	if (!filename || !*filename) {
		snprintf(ed->message, sizeof(ed->message),
			 "No filename: open a page or file to save");
		return false;
	}
	if (!force && ed->filename && !strcmp(filename, ed->filename)) {
		/* The file should still hold what was last read or saved (saved_hash). It may also
         * already match this text, in which case nothing would be lost. */
		struct editor disk = { 0 };
		bool changed = editor_open(&disk, filename) &&
			       disk.saved_hash != ed->saved_hash &&
			       disk.saved_hash != editor_hash(ed);
		editor_destroy(&disk);
		if (changed) {
			snprintf(
				ed->message, sizeof(ed->message),
				"Changed on disk since it was read (:e! to reload, :w! to overwrite)");
			return false;
		}
	}
	char *new_name = copy_string(filename);
	if (!new_name) {
		snprintf(ed->message, sizeof(ed->message), "Out of memory");
		return false;
	}
	const char *data = ed->text;
	char *encoded = NULL;
	size_t bytes = ed->length;
	if (ed->crlf) {
		size_t newlines = 0;
		for (size_t i = 0; i < ed->length; ++i)
			if (ed->text[i] == '\n')
				++newlines;
		if (newlines > SIZE_MAX - bytes ||
		    !(encoded = malloc(bytes + newlines +
				       (bytes + newlines == 0)))) {
			free(new_name);
			snprintf(ed->message, sizeof(ed->message),
				 "Out of memory encoding CRLF lines");
			return false;
		}
		size_t output = 0;
		for (size_t i = 0; i < ed->length; ++i) {
			if (ed->text[i] == '\n')
				encoded[output++] = '\r';
			encoded[output++] = ed->text[i];
		}
		bytes = output;
		data = encoded;
	}
	bool saved = platform_file_write_atomic(
		filename, data, bytes, ed->message, sizeof(ed->message));
	free(encoded);
	if (!saved) {
		free(new_name);
		return false;
	}
	free(ed->filename);
	ed->filename = new_name;
	ed->modified = false;
	ed->saved_hash = editor_hash(ed);
	snprintf(ed->message, sizeof(ed->message), "Written %zu bytes", bytes);
	if (ed->on_save)
		ed->on_save(ed->on_save_data);
	return true;
}

/* Checkpoints describe the state before a whole line, including any open
 * Markdown fence. Only index the part of the document we have visited. */
struct checkpoint {
	size_t offset, line;
	char fence;
};
enum { INDEX_STEP = 8192 };

static size_t newlines(const char *text, size_t length)
{
	size_t n = 0;
	for (size_t i = 0; i < length; ++n) {
		const char *next = memchr(text + i, '\n', length - i);
		if (!next)
			break;
		i = (size_t)(next - text) + 1;
	}
	return n;
}

static size_t upper_bound(const struct line_index *index, size_t value,
			  bool by_line)
{
	size_t lo = 0, hi = index->used;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		const struct checkpoint *c = &index->points[mid];
		if ((by_line ? c->line : c->offset) <= value)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

static struct checkpoint preceding(const struct editor *ed, size_t value,
				   bool by_line)
{
	size_t n = upper_bound(&ed->lines, value, by_line);
	return n ? ed->lines.points[n - 1] : (struct checkpoint){ 0 };
}

static void advance_line(const struct editor *ed, struct checkpoint *c,
			 size_t next)
{
	char marker = editor_fence(ed, c->offset);
	if (marker)
		c->fence = !c->fence	      ? marker :
			   c->fence == marker ? 0 :
						c->fence;
	c->offset = next;
	++c->line;
}

void editor_index_lines(struct editor *ed, size_t through)
{
	struct line_index *idx = &ed->lines;
	if (!idx->total)
		idx->total = newlines(ed->text, ed->length) + 1;
	if (through > ed->length)
		through = ed->length;
	struct checkpoint c = idx->used ? idx->points[idx->used - 1] :
					  (struct checkpoint){ 0 };
	if (through <= c.offset || through - c.offset < INDEX_STEP)
		return;
	size_t last = c.offset;
	while (c.offset < through) {
		size_t end = editor_line_end(ed, c.offset);
		if (end >= through)
			break;
		advance_line(ed, &c, end + 1);
		if (c.offset - last < INDEX_STEP)
			continue;
		if (idx->used == idx->capacity) {
			size_t capacity = idx->capacity ? idx->capacity * 2 : 8;
			struct checkpoint *points = realloc(
				idx->points, capacity * sizeof(*points));
			if (!points)
				return; /* Lookups can always scan from the previous point. */
			idx->points = points;
			idx->capacity = capacity;
		}
		idx->points[idx->used++] = c;
		last = c.offset;
	}
}

void editor_before_replace(struct editor *ed, size_t from, size_t to,
			   const char *text, size_t length)
{
	struct line_index *idx = &ed->lines;
	if (idx->total) {
		idx->total -= newlines(ed->text + from, to - from);
		idx->total += newlines(text, length);
	}
	idx->used = upper_bound(idx, from, false);
	if (idx->capacity && ed->length - (to - from) + length < INDEX_STEP) {
		free(idx->points);
		idx->points = NULL;
		idx->capacity = 0;
	}
	/* The unchanged ends bound all edits since the last media scan. */
	if (from < ed->media_prefix)
		ed->media_prefix = from;
	if (ed->length - to < ed->media_suffix)
		ed->media_suffix = ed->length - to;
}

char editor_fence_before(const struct editor *ed, size_t start)
{
	struct checkpoint c = preceding(ed, start, false);
	while (c.offset < start) {
		size_t end = editor_line_end(ed, c.offset);
		if (end >= start)
			break;
		advance_line(ed, &c, end + 1);
	}
	return c.fence;
}

size_t editor_line_at(const struct editor *ed, size_t line)
{
	struct checkpoint c = preceding(ed, line, true);
	size_t p = c.offset;
	while (c.line < line && p < ed->length) {
		p = editor_line_end(ed, p);
		if (p < ed->length)
			++p;
		++c.line;
	}
	return p;
}
size_t editor_line_number(const struct editor *ed, size_t pos)
{
	if (pos >= ed->length) {
		if (ed->lines.total)
			return ed->lines.total - 1;
		pos = ed->length;
	}
	struct checkpoint c = preceding(ed, pos, false);
	return c.line + (pos > c.offset ?
				 newlines(ed->text + c.offset, pos - c.offset) :
				 0);
}
size_t editor_line_count(const struct editor *ed)
{
	return editor_line_number(ed, ed->length) + 1;
}
void editor_clamp(struct editor *ed)
{
	if (ed->cursor > ed->length)
		ed->cursor = ed->length;
	size_t start = editor_line_start(ed, ed->cursor),
	       end = editor_line_end(ed, ed->cursor);
	if (ed->mode != INSERT && ed->cursor == end && end > start)
		ed->cursor = editor_previous(ed, end);
}
bool editor_reload(struct editor *ed)
{
	if (!ed->filename)
		return false;
	struct editor other = { 0 };
	if (!editor_open(&other, ed->filename)) {
		snprintf(ed->message, sizeof(ed->message), "%s", other.message);
		editor_destroy(&other);
		return false;
	}
	free(ed->lines.points);
	ed->lines = (struct line_index){ 0 };
	ed->media_prefix = ed->media_suffix = 0;
	free(ed->text);
	ed->text = other.text;
	other.text = NULL;
	ed->length = other.length;
	ed->capacity = other.capacity;
	ed->crlf = other.crlf;
	ed->saved_hash = other.saved_hash;
	ed->modified = false;
	++ed->revision;
	memset(ed->marks, 0, sizeof(ed->marks));
	ed->context = 0;
	ed->jump_count = ed->jump_index = 0;
	editor_history_clear(ed);
	editor_destroy(&other);
	editor_clamp(ed);
	return true;
}

char editor_fence(const struct editor *ed, size_t p)
{
	/* The marker must fit in the first six bytes and cannot span a newline. */
	size_t start = p;
	while (p < ed->length && p - start < 3 && ed->text[p] == ' ')
		++p;
	if (p >= ed->length || ed->length - p < 3 ||
	    (ed->text[p] != '`' && ed->text[p] != '~'))
		return 0;
	return ed->text[p] == ed->text[p + 1] &&
			       ed->text[p] == ed->text[p + 2] ?
		       ed->text[p] :
		       0;
}
bool editor_code_block(const struct editor *ed, size_t position, size_t *from,
		       size_t *to)
{
	char fence = 0;
	size_t open = 0, body = 0, line = 0;
	for (;;) {
		size_t end = editor_line_end(ed, line);
		char marker = editor_fence(ed, line);
		if (!fence && marker) {
			fence = marker;
			open = line;
			body = end < ed->length ? end + 1 : end;
		} else if (fence && marker == fence) {
			if (position >= open && position <= end) {
				*from = body;
				*to = line > body ? line - 1 : body;
				return true;
			}
			fence = 0;
		}
		if (end >= ed->length)
			break;
		line = end + 1;
	}
	/* As in the rendering, a block still open at the end runs to the end. */
	if (fence && position >= open) {
		*from = body;
		*to = ed->length;
		return true;
	}
	return false;
}
bool editor_heading(const struct editor *ed, size_t p)
{
	size_t start = editor_line_start(ed, p), end = editor_line_end(ed, p);
	if (start == end || ed->text[start] != '#')
		return false;
	size_t at = start;
	while (at < end && ed->text[at] == '#')
		++at;
	if (at - start > 6 || at == end || ed->text[at] != ' ')
		return false;
	return !editor_fence_before(ed, start);
}
