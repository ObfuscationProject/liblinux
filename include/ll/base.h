/* SPDX-License-Identifier: MIT */
/* Types, compiler annotations, errors, byte order and small helpers. */
#ifndef LL_BASE_H
#define LL_BASE_H

typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef unsigned long long u64;
typedef __INT8_TYPE__ s8;
typedef __INT16_TYPE__ s16;
typedef __INT32_TYPE__ s32;
typedef long long s64;
typedef u8 __u8;
typedef u16 __u16;
typedef u32 __u32;
typedef u64 __u64;
typedef s8 __s8;
typedef s16 __s16;
typedef s32 __s32;
typedef s64 __s64;
typedef u16 __le16, __be16, __sum16;
typedef u32 __le32, __be32, __wsum;
typedef u64 __le64, __be64;
typedef u16 __virtio16;
typedef u32 __virtio32;
typedef u64 __virtio64;
typedef _Bool bool;
typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ssize_t, ptrdiff_t;
typedef __UINTPTR_TYPE__ uintptr_t;
typedef u64 dma_addr_t;
typedef u64 phys_addr_t;
typedef unsigned int gfp_t;
typedef u64 netdev_features_t;
typedef s64 ktime_t;
typedef unsigned short umode_t;
typedef unsigned int uint;
typedef unsigned short ushort;
typedef unsigned char u_char;
typedef u8 uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef u64 uint64_t;

#define true 1
#define false 0
#define NULL ((void *)0)

/* Annotations for checkers that we do not run. */
#define __rcu
#define __iomem
#define __percpu
#define __force
#define __user
#define __bitwise
#define __init
#define __exit
#define __must_check __attribute__((warn_unused_result))
#define __packed __attribute__((packed))
#define __aligned(n) __attribute__((aligned(n)))
#define __maybe_unused __attribute__((unused))
#define __always_unused __attribute__((unused))
#define noinline __attribute__((noinline))
#define __read_mostly
#define __always_inline inline __attribute__((always_inline))
#define __printf(text, first) __attribute__((format(__printf__, text, first)))
#define __noreturn __attribute__((noreturn))
#define fallthrough __attribute__((fallthrough))
#define ____cacheline_aligned_in_smp __aligned(L1_CACHE_BYTES)

#define L1_CACHE_BYTES 64
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define barrier() __asm__ volatile("" ::: "memory")
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, value) (*(volatile __typeof__(x) *)&(x) = (value))
#define static_assert(condition, ...) _Static_assert(condition, "" #condition)
#define BUILD_BUG_ON(condition) _Static_assert(!(condition), "BUILD_BUG_ON: " #condition)

#define offsetof(type, member) __builtin_offsetof(type, member)
#define container_of(pointer, type, member) \
	({ const volatile void *member_ = (pointer); (type *)((char *)member_ - offsetof(type, member)); })
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
#define BIT(n) (1ul << (n))
#define BIT_ULL(n) (1ull << (n))
#define GENMASK(high, low) ((~0ul >> (63 - (high))) & (~0ul << (low)))
#define ALIGN(x, a) (((x) + (__typeof__(x))(a) - 1) & ~((__typeof__(x))(a) - 1))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))

#define ll_pick(a, b, test) \
	({ __auto_type a_ = (a); __auto_type b_ = (b); a_ test b_ ? a_ : b_; })
#define min(a, b) ll_pick(a, b, <)
#define max(a, b) ll_pick(a, b, >)
#define min_t(type, a, b) min((type)(a), (type)(b))
#define max_t(type, a, b) max((type)(a), (type)(b))
#define clamp_t(type, value, low, high) min_t(type, max_t(type, value, low), high)
#define clamp(value, low, high) min(max(value, low), high)
#define roundup(x, a) (DIV_ROUND_UP(x, a) * (a))
#define rounddown(x, a) ((x) / (a) * (a))
#define swap(a, b) do { __auto_type swap_ = (a); (a) = (b); (b) = swap_; } while (0)

/* A structure that ends in a flexible array, followed by room for that array. */
#define TRAILING_OVERLAP(type, name, field, members) \
	union { type name; struct { unsigned char ll_head_##name[offsetof(type, field)]; members }; }

/* size of a structure with count elements in its flexible array, ~0 on overflow */
static inline size_t ll_struct_bytes(size_t head, size_t element, size_t count)
{
	size_t bytes;

	if (__builtin_mul_overflow(element, count, &bytes) || __builtin_add_overflow(bytes, head, &bytes))
		return ~(size_t)0;
	return bytes;
}
#define struct_size(pointer, member, count) \
	ll_struct_bytes(sizeof(*(pointer)), sizeof((pointer)->member[0]), count)
#define struct_size_t(type, member, count) struct_size((type *)NULL, member, count)

/* Linux errno values of the generic table. */
#define EPERM 1
#define ENOENT 2
#define EINTR 4
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define EBADF 9
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define EXDEV 18
#define ENODEV 19
#define EINVAL 22
#define ENFILE 23
#define EMFILE 24
#define ENOTTY 25
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EPIPE 32
#define ERANGE 34
#define EDEADLK 35
#define ENOSYS 38
#define ENODATA 61
#define EPROTO 71
#define EOVERFLOW 75
#define EOPNOTSUPP 95
#define EADDRNOTAVAIL 99
#define ENETDOWN 100
#define ETIMEDOUT 110
#define EALREADY 114
#define ECANCELED 125
/* Never leaves the kernel: a signal arrived while a request waited. */
#define ERESTARTSYS 512

#define MAX_ERRNO 4095
static inline void *ERR_PTR(long error)
{
	return (void *)error;
}
static inline long PTR_ERR(const void *pointer)
{
	return (long)pointer;
}
static inline bool IS_ERR(const void *pointer)
{
	return (unsigned long)pointer >= (unsigned long)-MAX_ERRNO;
}
static inline bool IS_ERR_OR_NULL(const void *pointer)
{
	return !pointer || IS_ERR(pointer);
}

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the first two targets are little-endian"
#endif
#define cpu_to_le16(x) ((__le16)(x))
#define cpu_to_le32(x) ((__le32)(x))
#define cpu_to_le64(x) ((__le64)(x))
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define le64_to_cpu(x) ((u64)(x))
#define __le16_to_cpu(x) le16_to_cpu(x)
#define __cpu_to_le16(x) cpu_to_le16(x)
#define htons(x) ((__be16)__builtin_bswap16(x))
#define ntohs(x) ((u16)__builtin_bswap16(x))
#define htonl(x) ((__be32)__builtin_bswap32(x))
#define ntohl(x) ((u32)__builtin_bswap32(x))
#define cpu_to_be16(x) htons(x)
#define cpu_to_be32(x) htonl(x)
#define be16_to_cpu(x) ntohs(x)
#define be32_to_cpu(x) ntohl(x)
#define cpu_to_le16s(pointer) ((void)(pointer))
#define le16_to_cpus(pointer) ((void)(pointer))
#define cpu_to_be16s(pointer) ((void)(*(pointer) = htons(*(pointer))))
#define upper_32_bits(x) ((u32)((u64)(x) >> 32))
#define lower_32_bits(x) ((u32)(x))

/* A field of a register, described by its mask. */
#define FIELD_GET(mask, value) ((__typeof__(mask))(((value) & (mask)) / ((mask) & -(mask))))
#define FIELD_PREP(mask, value) (((__typeof__(mask))(value) * ((mask) & -(mask))) & (mask))
/* Divides in place and gives the remainder. */
#define do_div(value, divisor) ({ const u32 rest_ = (u32)((value) % (divisor)); (value) /= (divisor); rest_; })
#define check_add_overflow(a, b, sum) __builtin_add_overflow(a, b, sum)

/* 1 for an option that is defined as 1, else 0. */
#define LL_ARGUMENT_1 0,
#define LL_SECOND(ignored, value, ...) value
#define LL_ENABLED_3(comma) LL_SECOND(comma 1, 0)
#define LL_ENABLED_2(value) LL_ENABLED_3(LL_ARGUMENT_##value)
#define IS_ENABLED(option) LL_ENABLED_2(option)

void *memcpy(void *to, const void *from, size_t size);
void *memmove(void *to, const void *from, size_t size);
void *memset(void *to, int byte, size_t size);
int memcmp(const void *a, const void *b, size_t size);
size_t strlen(const char *text);
int strcmp(const char *a, const char *b);
ssize_t ll_strscpy(char *to, const char *from, size_t size);
#define strscpy(to, from, ...) ll_strscpy(to, from, sizeof(to) __VA_OPT__(* 0 + (__VA_ARGS__)))
int snprintf(char *to, size_t size, const char *format, ...) __printf(3, 4);
int sprintf(char *to, const char *format, ...) __printf(2, 3);
int vsnprintf(char *to, size_t size, const char *format, __builtin_va_list list);

/* One line for the supervisor's log. */
void ll_log(const char *format, ...) __printf(1, 2);
/* Ends the domain. The supervisor resets the device and takes everything back. */
void ll_panic(const char *reason) __noreturn;

#define BUG_ON(condition) do { if (unlikely(condition)) ll_panic("BUG_ON: " #condition); } while (0)
#define BUG() ll_panic("BUG")
#define WARN_ON(condition) \
	({ bool warn_ = !!(condition); if (unlikely(warn_)) ll_log("warning: %s", #condition); warn_; })
#define WARN_ON_ONCE(condition) \
	({ static bool said_; bool warn_ = !!(condition); \
	   if (unlikely(warn_) && !said_) { said_ = true; ll_log("warning: %s", #condition); } warn_; })

#ifndef KBUILD_MODNAME
#define KBUILD_MODNAME "driver"
#endif
#ifndef pr_fmt
#define pr_fmt(format) format
#endif
#define KERN_INFO ""
#define pr_err(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
#define pr_warn(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
#define pr_notice(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
#define pr_info(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
/* Checked by the compiler, never printed. */
#define pr_debug(...) do { if (0) ll_log(__VA_ARGS__); } while (0)

#endif
