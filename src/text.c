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

/* What stands between the percent sign and the letter of a conversion. */
struct field {
	int width, precision;
	bool left, zero, plus, space, prefix;
	/* 0 for int, 1 and 2 for longer ones, -1 and -2 for shorter ones. */
	int longs;
};

static void put_text(struct out *out, const char *text, size_t length, const struct field *field)
{
	for (int i = (int)length; !field->left && i < field->width; ++i)
		put(out, ' ');
	for (size_t i = 0; i < length; ++i)
		put(out, text[i]);
	for (int i = (int)length; field->left && i < field->width; ++i)
		put(out, ' ');
}

static void put_number(struct out *out, u64 value, char sign, unsigned int base, bool capital, const struct field *field)
{
	static const char letters[] = "0123456789abcdef0123456789ABCDEF";
	char number[64], before[3];
	size_t count = 0, extra = 0;
	int zeros, spaces;

	do {
		number[sizeof(number) - ++count] = letters[value % base + (capital ? 16 : 0)];
		value /= base;
	} while (value);
	if (sign)
		before[extra++] = sign;
	if (field->prefix && base == 16) {
		before[extra++] = '0';
		before[extra++] = capital ? 'X' : 'x';
	}
	zeros = field->precision - (int)count;
	if (field->precision < 0 && field->zero && !field->left)
		zeros = field->width - (int)(count + extra);
	zeros = zeros < 0 ? 0 : zeros;
	spaces = field->width - (int)(count + extra) - zeros;
	for (int i = 0; !field->left && i < spaces; ++i)
		put(out, ' ');
	for (size_t i = 0; i < extra; ++i)
		put(out, before[i]);
	while (zeros--)
		put(out, '0');
	for (size_t i = sizeof(number) - count; i < sizeof(number); ++i)
		put(out, number[i]);
	for (int i = 0; field->left && i < spaces; ++i)
		put(out, ' ');
}

static int number_of(const char **format)
{
	int value = 0;

	for (; **format >= '0' && **format <= '9'; ++*format)
		value = value * 10 + **format - '0';
	return value;
}

static void format_into(struct out *out, const char *format, va_list list);

/* Letters behind %p say what is there. The number of letters that were used. */
static unsigned int put_pointer(struct out *out, const char *kind, const void *value, const struct field *field)
{
	static const struct field two = { .width = 2, .precision = -1, .zero = true }, plain = { .precision = -1 };

	if (kind[0] == 'M' && value) {
		for (int i = 0; i < 6; ++i) {
			if (i)
				put(out, ':');
			put_number(out, ((const u8 *)value)[i], 0, 16, false, &two);
		}
		return 1;
	}
	if (kind[0] == 'V' && value) {
		const struct va_format *const inner = value;
		va_list copy;

		va_copy(copy, *inner->va);
		format_into(out, inner->fmt, copy);
		va_end(copy);
		return 1;
	}
	if (kind[0] == 'e' && IS_ERR(value)) {
		put_number(out, (u64)-PTR_ERR(value), '-', 10, false, field);
		return 1;
	}
	if (kind[0] == '4' && kind[1] == 'c' && kind[2] == 'c' && value) {
		const u32 code = *(const u32 *)value;

		for (int i = 0; i < 4; ++i) {
			const char letter = (char)(code >> (8 * i) & (i == 3 ? 0x7f : 0xff));

			put(out, letter >= ' ' && letter <= '~' ? letter : '.');
		}
		put_text(out, code >> 31 ? " big-endian (0x" : " little-endian (0x", code >> 31 ? 15 : 18, &plain);
		put_number(out, code, 0, 16, false, &(struct field){ .width = 8, .precision = -1, .zero = true });
		put(out, ')');
		return 3;
	}
	/* Addresses stay out of the log. */
	put_text(out, value ? "(ptr)" : "(null)", value ? 5 : 6, field);
	return kind[0] == 'e' || kind[0] == 's' || kind[0] == 'S' || kind[0] == 'K' ? 1 :
	       kind[0] == '4' && kind[1] == 'c' && kind[2] == 'c'		    ? 3 :
	       kind[0] == 'O' && kind[1] == 'F'					    ? (kind[2] == 'f' && kind[3] == 'c' ? 4 : 2) :
										      0;
}

static void format_into(struct out *out, const char *format, va_list list)
{
	for (; *format; ++format) {
		struct field field = { .precision = -1 };

		if (*format != '%') {
			put(out, *format);
			continue;
		}
		for (++format;; ++format) {
			if (*format == '-')
				field.left = true;
			else if (*format == '0')
				field.zero = true;
			else if (*format == '+')
				field.plus = true;
			else if (*format == ' ')
				field.space = true;
			else if (*format == '#')
				field.prefix = true;
			else
				break;
		}
		if (*format == '*') {
			field.width = va_arg(list, int);
			++format;
			if (field.width < 0) {
				field.width = -field.width;
				field.left = true;
			}
		} else {
			field.width = number_of(&format);
		}
		if (*format == '.') {
			if (*++format == '*') {
				field.precision = va_arg(list, int);
				++format;
			} else {
				field.precision = number_of(&format);
			}
		}
		for (;; ++format) {
			if (*format == 'l')
				++field.longs;
			else if (*format == 'z' || *format == 't' || *format == 'j')
				field.longs = 2;
			else if (*format == 'h')
				--field.longs;
			else
				break;
		}
		switch (*format) {
		case '%':
			put(out, '%');
			break;
		case 'c': {
			const char letter = (char)va_arg(list, int);

			put_text(out, &letter, 1, &field);
			break;
		}
		case 's': {
			const char *text = va_arg(list, const char *);
			size_t length = 0;

			text = text ? text : "(null)";
			while (length != (size_t)field.precision && text[length])
				++length;
			put_text(out, text, length, &field);
			break;
		}
		case 'd':
		case 'i': {
			s64 value = field.longs > 0 ? va_arg(list, long long) : va_arg(list, int);

			value = field.longs == -1 ? (short)value : field.longs < -1 ? (signed char)value : value;
			put_number(out, value < 0 ? -(u64)value : (u64)value,
				   value < 0 ? '-' : field.plus ? '+' : field.space ? ' ' : 0, 10, false, &field);
			break;
		}
		case 'o':
		case 'u':
		case 'x':
		case 'X': {
			u64 value = field.longs > 0 ? va_arg(list, unsigned long long) : va_arg(list, unsigned int);

			value = field.longs == -1 ? (u16)value : field.longs < -1 ? (u8)value : value;
			put_number(out, value, 0, *format == 'u' ? 10 : *format == 'o' ? 8 : 16, *format == 'X', &field);
			break;
		}
		case 'p':
			format += put_pointer(out, format + 1, va_arg(list, const void *), &field);
			break;
		default:
			ll_panic("unknown conversion in a format");
		}
	}
}

int vsnprintf(char *to, size_t size, const char *format, __builtin_va_list list)
{
	struct out out = { to, size, 0 };
	va_list copy;

	/* An array on one machine and a record on the other, so it goes on as a copy. */
	va_copy(copy, list);
	format_into(&out, format, copy);
	va_end(copy);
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
	ll_service_log(line);
#ifdef LL_HOST
	ll_host_log(line);
#endif
}
