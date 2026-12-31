/* SPDX-License-Identifier: MIT */
/* Memory and string functions, formatted text and the last lines of the log. */
#include "runtime.h"

#ifndef LL_HOST
void *memcpy(void *to, const void *from, size_t size)
{
	u8 *out = to;
	const u8 *in = from;

	while (size >= 8) {
		*(u64 __attribute__((aligned(1), may_alias)) *)out = *(const u64 __attribute__((aligned(1), may_alias)) *)in;
		out += 8, in += 8, size -= 8;
	}
	while (size--) {
		*out++ = *in++;
		barrier();
	}
	return to;
}

void *memset(void *to, int byte, size_t size)
{
	volatile u8 *out = to;

	while (size--)
		*out++ = (u8)byte;
	return to;
}

void *memmove(void *to, const void *from, size_t size)
{
	volatile u8 *out = to;
	const u8 *in = from;

	if (out <= in || out >= in + size)
		return memcpy(to, from, size);
	while (size--)
		out[size] = in[size];
	return to;
}

int memcmp(const void *a, const void *b, size_t size)
{
	const volatile u8 *x = a, *y = b;

	for (; size; ++x, ++y, --size)
		if (*x != *y)
			return *x - *y;
	return 0;
}

size_t strlen(const char *text)
{
	const volatile char *end = text;

	while (*end)
		++end;
	return (size_t)(end - text);
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return (u8)*a - (u8)*b;
}
#endif

ssize_t ll_strscpy(char *to, const char *from, size_t size)
{
	size_t i = 0;

	if (!size)
		return -E2BIG;
	for (; i < size - 1 && from[i]; ++i)
		to[i] = from[i];
	to[i] = 0;
	return from[i] ? -E2BIG : (ssize_t)i;
}

struct out {
	char *text;
	size_t size, length;
};

static void put(struct out *out, char ch)
{
	if (out->length + 1 < out->size)
		out->text[out->length] = ch;
	++out->length;
}

static void put_field(struct out *out, const char *text, size_t length, int width, bool zero)
{
	for (int i = (int)length; i < width; ++i)
		put(out, zero ? '0' : ' ');
	while (length--)
		put(out, *text++);
}

static size_t digits(char *end, u64 value, unsigned int base, const char *letters)
{
	size_t count = 0;

	do {
		*--end = letters[value % base];
		value /= base;
		++count;
	} while (value);
	return count;
}

int vsnprintf(char *to, size_t size, const char *format, __builtin_va_list list)
{
	static const char lower[] = "0123456789abcdef", upper[] = "0123456789ABCDEF";
	struct out out = { to, size, 0 };

	for (; *format; ++format) {
		char number[24];
		char *const end = number + sizeof(number);
		int width = 0, longs = 0;
		bool zero = false;

		if (*format != '%') {
			put(&out, *format);
			continue;
		}
		for (++format; *format == '0'; ++format)
			zero = true;
		for (; *format >= '0' && *format <= '9'; ++format)
			width = width * 10 + *format - '0';
		for (; *format == 'l' || *format == 'z'; ++format)
			longs += *format == 'z' ? 2 : 1;
		switch (*format) {
		case '%':
			put(&out, '%');
			break;
		case 'c':
			put(&out, (char)__builtin_va_arg(list, int));
			break;
		case 's': {
			const char *text = __builtin_va_arg(list, const char *);

			text = text ? text : "(null)";
			put_field(&out, text, strlen(text), width, false);
			break;
		}
		case 'd':
		case 'i': {
			const s64 value = longs ? __builtin_va_arg(list, long long) : __builtin_va_arg(list, int);
			size_t count = digits(end, value < 0 ? -(u64)value : (u64)value, 10, lower);

			if (value < 0 && zero) {
				put(&out, '-');
				--width;
			} else if (value < 0) {
				*(end - ++count) = '-';
			}
			put_field(&out, end - count, count, width, zero);
			break;
		}
		case 'u':
		case 'x':
		case 'X': {
			const u64 value = longs ? __builtin_va_arg(list, unsigned long long)
						: __builtin_va_arg(list, unsigned int);
			const size_t count =
				digits(end, value, *format == 'u' ? 10 : 16, *format == 'X' ? upper : lower);

			put_field(&out, end - count, count, width, zero);
			break;
		}
		case 'p': {
			const void *value = __builtin_va_arg(list, const void *);

			/* %pM: a hardware address. Other addresses stay out of the log. */
			if (format[1] == 'M') {
				++format;
				for (int i = 0; i < 6; ++i) {
					if (i)
						put(&out, ':');
					put(&out, lower[((const u8 *)value)[i] >> 4]);
					put(&out, lower[((const u8 *)value)[i] & 15]);
				}
			} else {
				put_field(&out, value ? "(ptr)" : "(null)", value ? 5 : 6, width, false);
			}
			break;
		}
		default:
			ll_panic("unknown conversion in a format");
		}
	}
	if (size)
		to[out.length < size ? out.length : size - 1] = 0;
	return (int)out.length;
}

int snprintf(char *to, size_t size, const char *format, ...)
{
	__builtin_va_list list;
	int length;

	__builtin_va_start(list, format);
	length = vsnprintf(to, size, format, list);
	__builtin_va_end(list);
	return length;
}

int sprintf(char *to, const char *format, ...)
{
	__builtin_va_list list;
	int length;

	__builtin_va_start(list, format);
	length = vsnprintf(to, 0x7fffffff, format, list);
	__builtin_va_end(list);
	return length;
}

/* The supervisor prints the last line when a domain ends. A debugger finds a few more here. */
char ll_log_lines[8][128];
unsigned int ll_log_next;

void ll_log(const char *format, ...)
{
	char *line = ll_log_lines[ll_log_next++ % ARRAY_SIZE(ll_log_lines)];
	__builtin_va_list list;

	__builtin_va_start(list, format);
	vsnprintf(line, sizeof(ll_log_lines[0]), format, list);
	__builtin_va_end(list);
	if (ll_shared)
		memcpy(ll_shared->text, line, sizeof(ll_shared->text));
#ifdef LL_HOST
	ll_host_log(line);
#endif
}
