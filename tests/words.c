// SPDX-License-Identifier: MIT
// Formats, texts and arrays of the runtime, compared with the C library where it has the same.
#include "runtime.h"
#include <ll/file.h>
#include <ll/misc.h>
#include <ll/model.h>

int printf(const char* format, ...);
void* aligned_alloc(size_t alignment, size_t size);
void exit(int status) __noreturn;
void free(void* memory);

#define CHECK(condition) \
    do \
    { \
        if (!(condition)) \
        { \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            exit(1); \
        } \
    } while (0)

void ll_panic(const char* reason)
{
    printf("panic: %s\n", reason);
    exit(1);
}

void ll_refuse(const char* text)
{
    ll_panic(text);
}

static char last_line[128];

void ll_service_log(const char* line)
{
    (void)strscpy(last_line, line);
}

void ll_host_log(const char* line)
{
    (void)line;
}

volatile unsigned long jiffies;

// The expected text is written by hand, because the runtime's formats replace the library's in this process.
#define FORMAT(expected, ...) \
    do \
    { \
        char to_[200]; \
        const int length_ = snprintf(to_, sizeof(to_), __VA_ARGS__); \
        if (length_ != (int)strlen(expected) || strcmp(to_, expected)) \
        { \
            printf("%s:%d: \"%s\", not \"%s\"\n", __FILE__, __LINE__, to_, expected); \
            exit(1); \
        } \
    } while (0)

static int outer(char* to, size_t size, const char* format, ...)
{
    struct va_format inner = {.fmt = format};
    va_list list;
    va_start(list, format);
    inner.va = &list;
    const int length = snprintf(to, size, "<%pV|%d>", &inner, 7);
    va_end(list);
    return length;
}

static void formats(void)
{
    const char* volatile nothing = NULL;
    const u32 code = 0x34325258, big = 0x80000000u | 0x34325258;
    char to[64];
    FORMAT("5 -5 +5  5", "%d %i %+d % d", 5, -5, 5, 5);
    FORMAT("   42|42   |00042|   -7|-0007", "%5d|%-5d|%05d|%5d|%05d", 42, 42, 42, -7, -7);
    FORMAT("ff FF 0xff 0X00FF 377", "%x %X %#x %#06X %o", 255, 255, 255, 255, 255);
    FORMAT("0012  0012 -0012", "%.4d %5.4d %.4d", 12, 12, -12);
    FORMAT("18446744073709551615 -9223372036854775808", "%llu %lld", ~0ull, (long long)(1ull << 63));
    FORMAT("44 -1 4660", "%hhu %hd %hu", 300, 0xffff, 0x11234);
    FORMAT("123 7", "%zu %ld", (size_t)123, 7l);
    FORMAT("abc|  abc|abc  |ab|(null)", "%s|%5s|%-5s|%.2s|%s", "abc", "abc", "abc", "abc", nothing);
    FORMAT("  x|ab", "%*c|%.*s", 3, 'x', 2, "abcdef");
    FORMAT("x  |100%", "%*c|%d%%", -3, 'x', 100);
    FORMAT("52:54:00:12:34:56", "%pM", "\x52\x54\x00\x12\x34\x56");
    FORMAT("XR24 little-endian (0x34325258).", "%p4cc.", &code);
    FORMAT("XR24 big-endian (0xb4325258)", "%p4cc", &big);
    FORMAT("-12 (ptr)s", "%pe %ps%s", ERR_PTR(-12), formats, "s");
    CHECK(outer(to, sizeof(to), "%s=%d", "a", 3) == 7 && !strcmp(to, "<a=3|7>"));
    CHECK(snprintf(to, 4, "%s", "abcdef") == 6 && !strcmp(to, "abc") && snprintf(NULL, 0, "%d", 1234) == 4);
    CHECK(scnprintf(to, 4, "%s", "abcdef") == 3 && scnprintf(to, 9, "%s", "abc") == 3 && !scnprintf(to, 0, "x"));
    ll_log("line %d", 12);
    CHECK(!strcmp(last_line, "line 12"));
    print_hex_dump("", "at: ", DUMP_PREFIX_NONE, 16, 1, "\x01\xff", 2, false);
    CHECK(!strcmp(last_line, "at: 01 ff "));
}

static int by_value(const void* a, const void* b)
{
    const u32 left = *(const u32*)a, right = *(const u32*)b;
    return left < right ? -1 : left > right;
}

static unsigned exchanges;
static void swap_twelve(void* a, void* b, int size)
{
    u32 keep[3];
    CHECK(size == 12);
    memcpy(keep, a, 12), memcpy(a, b, 12), memcpy(b, keep, 12);
    ++exchanges;
}

static void sorting(void)
{
    static u32 values[3 * 257];
    u32 seed = 1;
    for (size_t count = 0; count <= 257; ++count)
        for (unsigned with = 0; with < 2; ++with)
        {
            u64 sum = 0, after = 0;
            for (size_t i = 0; i < count; ++i)
            {
                seed = seed * 1103515245 + 12345;
                values[3 * i] = seed >> 8 & 127;
                values[3 * i + 1] = values[3 * i] * 5;
                sum += values[3 * i];
            }
            sort(values, count, 12, by_value, with ? swap_twelve : NULL);
            for (size_t i = 0; i < count; ++i)
            {
                CHECK(values[3 * i + 1] == values[3 * i] * 5 && (!i || values[3 * i - 3] <= values[3 * i]));
                after += values[3 * i];
            }
            CHECK(sum == after);
        }
    CHECK(exchanges);
}

static void texts(void)
{
    char* end;
    char to[8];
    CHECK(simple_strtol("-12x", &end, 10) == -12 && *end == 'x' && simple_strtol("0x1F", NULL, 0) == 31);
    CHECK(simple_strtol("017", NULL, 0) == 15 && simple_strtol("ff", NULL, 16) == 255 && !simple_strtol("z", &end, 10));
    CHECK(str_has_prefix("video=x", "video=") == 6 && !str_has_prefix("vid", "video") && strnchr("abc", 2, 'c') == NULL);
    CHECK(!memchr_inv("\0\0\0", 0, 3) && *(const char*)memchr_inv("aab", 'a', 3) == 'b');
    ll_strtomem_pad(to, sizeof(to), "abc", 'x');
    CHECK(!memcmp(to, "abcxxxxx", 8));
    ll_strtomem_pad(to, sizeof(to), "abcdefghij", 'x');
    CHECK(!memcmp(to, "abcdefgh", 8));
    CHECK(sysfs_streq("on\n", "on") && sysfs_streq("on", "on\n") && !sysfs_streq("on", "off") && !sysfs_streq("o", "on"));

    char* text = kasprintf(GFP_KERNEL, "%s-%d", "card", 0);
    CHECK(text && !strcmp(text, "card-0"));
    text = krealloc(text, 5000, GFP_KERNEL);
    CHECK(text && !strcmp(text, "card-0"));
    CHECK(!krealloc(text, 0, GFP_KERNEL));

    char room[16];
    struct seq_file file = {.buf = room, .size = sizeof(room)};
    seq_printf(&file, "%d,", 1);
    seq_puts(&file, "two");
    seq_putc(&file, '!');
    CHECK(file.count == 6 && !memcmp(room, "1,two!", 6));
    seq_puts(&file, "0123456789");
    CHECK(file.count == 16);
    file.count = 0;
    seq_puts(&file, "0123456789abcdefg");
    CHECK(file.count == file.size);
    struct seq_buf buffer;
    seq_buf_init(&buffer, room, sizeof(room));
    CHECK(!seq_buf_printf(&buffer, "%s", "0123456789") && !seq_buf_has_overflowed(&buffer));
    CHECK(seq_buf_printf(&buffer, "%s", "0123456789") && seq_buf_has_overflowed(&buffer));
    CHECK(!strcmp(seq_buf_str(&buffer), "012345678901234"));

    struct ratelimit_state often = {.interval = 5 * HZ, .burst = 2};
    CHECK(__ratelimit(&often) && __ratelimit(&often) && !__ratelimit(&often));
    jiffies += 5 * HZ + 1;
    CHECK(__ratelimit(&often));
}

int main(void)
{
    void* const heap = aligned_alloc(65536, 65536);
    ll_heap_init(heap, 65536);
    formats();
    sorting();
    texts();
    CHECK(!ll_heap_used());
    free(heap);
    printf("liblinux scope=hosted formats=pass sorting=pass texts=pass\n");
    return 0;
}
