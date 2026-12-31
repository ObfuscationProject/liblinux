/* SPDX-License-Identifier: MIT */
/* Text and arrays beyond the few functions that every driver needs. */
#include <ll/misc.h>
#include <ll/model.h>

#ifndef LL_HOST
char *strcpy(char *to, const char *from)
{
	return memcpy(to, from, strlen(from) + 1);
}

char *strchr(const char *text, int byte)
{
	for (; *text != (char)byte; ++text)
		if (!*text)
			return NULL;
	return (char *)text;
}

char *strrchr(const char *text, int byte)
{
	const char *last = NULL;

	do
		if (*text == (char)byte)
			last = text;
	while (*text++);
	return (char *)last;
}

int strncmp(const char *a, const char *b, size_t size)
{
	for (; size; ++a, ++b, --size)
		if (*a != *b || !*a)
			return (u8)*a - (u8)*b;
	return 0;
}

size_t strnlen(const char *text, size_t size)
{
	size_t length = 0;

	while (length < size && text[length])
		++length;
	return length;
}
#endif

char *strnchr(const char *text, size_t size, int byte)
{
	for (; size-- && *text; ++text)
		if (*text == (char)byte)
			return (char *)text;
	return NULL;
}

size_t str_has_prefix(const char *text, const char *start)
{
	const size_t length = strlen(start);

	return strncmp(text, start, length) ? 0 : length;
}

void *memchr_inv(const void *memory, int byte, size_t size)
{
	for (const u8 *at = memory; size; ++at, --size)
		if (*at != (u8)byte)
			return (void *)at;
	return NULL;
}

void ll_strtomem_pad(char *to, size_t size, const char *from, int byte)
{
	const size_t length = strnlen(from, size);

	memcpy(to, from, length);
	memset(to + length, byte, size - length);
}

long simple_strtol(const char *text, char **end, unsigned int base)
{
	const bool minus = *text == '-';
	unsigned long value = 0;

	text += minus;
	if ((!base || base == 16) && text[0] == '0' && tolower(text[1]) == 'x') {
		base = 16;
		text += 2;
	} else if (!base) {
		base = text[0] == '0' ? 8 : 10;
	}
	for (;; ++text) {
		const unsigned int digit = isdigit(*text) ? (unsigned int)*text - '0' :
					   isalnum(*text) ? (unsigned int)tolower(*text) - 'a' + 10 :
							    base;

		if (digit >= base)
			break;
		value = value * base + digit;
	}
	if (end)
		*end = (char *)text;
	return (long)(minus ? -value : value);
}

int scnprintf(char *to, size_t size, const char *format, ...)
{
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(to, size, format, list);
	va_end(list);
	return !size ? 0 : (size_t)length < size ? length : (int)size - 1;
}

char *kvasprintf(gfp_t flags, const char *format, va_list list)
{
	va_list again;
	char *text;
	int length;

	va_copy(again, list);
	length = vsnprintf(NULL, 0, format, again);
	va_end(again);
	text = kmalloc((size_t)length + 1, flags);
	if (text)
		vsnprintf(text, (size_t)length + 1, format, list);
	return text;
}

char *kasprintf(gfp_t flags, const char *format, ...)
{
	va_list list;
	char *text;

	va_start(list, format);
	text = kvasprintf(flags, format, list);
	va_end(list);
	return text;
}

void *krealloc(const void *memory, size_t size, gfp_t flags)
{
	const size_t before = memory ? ll_alloc_size(memory) : 0;
	void *next;

	if (!size) {
		kfree(memory);
		return NULL;
	}
	if (size <= before)
		return (void *)memory;
	next = kmalloc(size, flags);
	if (next && memory) {
		memcpy(next, memory, before);
		kfree(memory);
	}
	return next;
}

static void exchange(u8 *a, u8 *b, size_t size)
{
	while (size--) {
		swap(*a, *b);
		++a, ++b;
	}
}

/* A heap in the array itself. */
void sort(void *records, size_t count, size_t size, int (*compare)(const void *a, const void *b),
	  void (*other)(void *a, void *b, int size))
{
	u8 *const base = records;
	size_t root = count / 2, end = count;

	while (end > 1) {
		size_t at;

		if (root) {
			--root;
		} else {
			--end;
			if (other)
				other(base, base + end * size, (int)size);
			else
				exchange(base, base + end * size, size);
		}
		for (at = root;;) {
			size_t child = 2 * at + 1;

			if (child >= end)
				break;
			if (child + 1 < end && compare(base + child * size, base + (child + 1) * size) < 0)
				++child;
			if (compare(base + at * size, base + child * size) >= 0)
				break;
			if (other)
				other(base + at * size, base + child * size, (int)size);
			else
				exchange(base + at * size, base + child * size, size);
			at = child;
		}
	}
}

struct kmem_cache *kmem_cache_create(const char *name, size_t size, size_t align, unsigned long flags,
				     void (*construct)(void *record))
{
	struct kmem_cache *const cache = kmalloc(sizeof(*cache), GFP_KERNEL);

	(void)name, (void)flags;
	/* Blocks are aligned to their own size, rounded up to a power of two. */
	BUG_ON(construct || align > max(size, 32));
	if (cache)
		*cache = (struct kmem_cache){ .size = size, .align = align };
	return cache;
}

void kmem_cache_destroy(struct kmem_cache *cache)
{
	kfree(cache);
}

void print_hex_dump(const char *level, const char *prefix, int prefix_type, int row, int group, const void *memory,
		    size_t size, bool ascii)
{
	const u8 *const bytes = memory;

	(void)level, (void)prefix_type, (void)row, (void)group, (void)ascii;
	for (size_t at = 0; at < size; at += 16) {
		char line[64];
		int length = 0;

		for (size_t i = at; i < size && i < at + 16; ++i)
			length += scnprintf(line + length, sizeof(line) - (size_t)length, "%02x ", bytes[i]);
		ll_log("%s%s", prefix, line);
	}
}

bool __ratelimit(struct ratelimit_state *state)
{
	if (!state->printed || time_after(jiffies, state->begin + (unsigned long)state->interval)) {
		state->begin = jiffies;
		state->printed = 0;
	}
	if (state->printed >= state->burst)
		return false;
	++state->printed;
	return true;
}

/* A text file. Too much text is cut off, and its owner sees that from the count. */
static void append(struct seq_file *text, const char *format, va_list list)
{
	const size_t room = text->size - text->count;
	const int length = vsnprintf(text->buf + text->count, room, format, list);

	text->count = (size_t)length < room ? text->count + (size_t)length : text->size;
}

void seq_printf(struct seq_file *text, const char *format, ...)
{
	va_list list;

	va_start(list, format);
	append(text, format, list);
	va_end(list);
}

int seq_write(struct seq_file *text, const void *data, size_t size)
{
	if (size > text->size - text->count) {
		text->count = text->size;
		return -1;
	}
	memcpy(text->buf + text->count, data, size);
	text->count += size;
	return 0;
}

void seq_puts(struct seq_file *text, const char *more)
{
	(void)seq_write(text, more, strlen(more));
}

void seq_putc(struct seq_file *text, char more)
{
	(void)seq_write(text, &more, 1);
}

int seq_buf_printf(struct seq_buf *text, const char *format, ...)
{
	const size_t room = text->len < text->size ? text->size - text->len : 0;
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(text->buffer + (room ? text->len : 0), room, format, list);
	va_end(list);
	if ((size_t)length < room) {
		text->len += (size_t)length;
		return 0;
	}
	text->len = text->size + 1;
	return -1;
}

const char *seq_buf_str(struct seq_buf *text)
{
	if (!text->size)
		return "";
	text->buffer[min(text->len, text->size - 1)] = 0;
	return text->buffer;
}

int sysfs_emit(char *to, const char *format, ...)
{
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(to, PAGE_SIZE, format, list);
	va_end(list);
	return min(length, (int)PAGE_SIZE - 1);
}

bool sysfs_streq(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return *a == *b || (!*a && b[0] == '\n' && !b[1]) || (!*b && a[0] == '\n' && !a[1]);
}
