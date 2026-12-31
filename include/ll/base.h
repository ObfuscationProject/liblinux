/* SPDX-License-Identifier: MIT */
/* Types, compiler annotations, errors, byte order and small helpers. */
#ifndef LL_BASE_H
#define LL_BASE_H

/* The domain runs on little-endian machines only. */
#define __LITTLE_ENDIAN 1234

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
typedef long long loff_t;
typedef u32 dev_t;
typedef int pid_t;
typedef unsigned short umode_t;
typedef unsigned int uint;
typedef unsigned short ushort;
typedef unsigned char u_char;
typedef u8 uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef u64 uint64_t;
typedef s8 int8_t;
typedef s16 int16_t;
typedef s32 int32_t;
typedef s64 int64_t;
typedef size_t __kernel_size_t;
typedef unsigned long ulong;
typedef u32 depot_stack_handle_t;

typedef __builtin_va_list va_list;
#define va_start(list, last) __builtin_va_start(list, last)
#define va_end(list) __builtin_va_end(list)
#define va_copy(to, from) __builtin_va_copy(to, from)
#define va_arg(list, type) __builtin_va_arg(list, type)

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
#define __malloc __attribute__((malloc))
#define __pure __attribute__((pure))
#define __must_hold(lock)
#define __acquires(lock)
#define __releases(lock)
#define __ref
#define __cold
#define __deprecated
#define __counted_by(member)
#define __counted_by_ptr(member)
#define __cacheline_aligned __aligned(L1_CACHE_BYTES)
#define __stringify(...) ll_stringify(__VA_ARGS__)
#define ll_stringify(...) #__VA_ARGS__
#define __packed __attribute__((packed))
#define __aligned(n) __attribute__((aligned(n)))
#define S_IRUGO 0444
#define S_IWUSR 0200
#define S_IRUSR 0400
#define __maybe_unused __attribute__((unused))
#define __always_unused __attribute__((unused))
#define noinline __attribute__((noinline))
#define __read_mostly
#define __always_inline inline __attribute__((always_inline))
#define __printf(text, first) __attribute__((format(__printf__, text, first)))
#define __noreturn __attribute__((noreturn))
#define fallthrough __attribute__((fallthrough))
#define ____cacheline_internodealigned_in_smp __aligned(L1_CACHE_BYTES)
#define ____cacheline_aligned_in_smp __aligned(L1_CACHE_BYTES)

#define L1_CACHE_BYTES 64
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define barrier() __asm__ volatile("" ::: "memory")
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, value) (*(volatile __typeof__(x) *)&(x) = (value))
#define static_assert(condition, ...) _Static_assert(condition, "" #condition)
/* For everything that the optimizer can work out, not only for constants of the language. */
#define BUILD_BUG_ON(condition) \
	do { \
		extern void ll_build_bug(void) __attribute__((error("BUILD_BUG_ON: " #condition))); \
		if (condition) \
			ll_build_bug(); \
	} while (0)

#define U8_MAX 0xffu
#define U16_MAX 0xffffu
#define U32_MAX 0xffffffffu
#define U64_MAX (~0ull)
#define S32_MAX 0x7fffffff
#define S64_MAX 0x7fffffffffffffffll
#define INT_MAX S32_MAX
#define INT_MIN (-INT_MAX - 1)
#define USHRT_MAX U16_MAX
#define UINT_MAX U32_MAX
#define LONG_MAX ((long)(~0ul >> 1))
#define ULONG_MAX (~0ul)
#define LLONG_MAX S64_MAX
#define SIZE_MAX (~(size_t)0)
#define PHYS_ADDR_MAX (~(phys_addr_t)0)
#define BITS_PER_BYTE 8
#define BITS_PER_TYPE(type) (sizeof(type) * BITS_PER_BYTE)
#define _THIS_IP_ 0ul
#define _RET_IP_ 0ul
#define __nonstring
#define BUILD_BUG_ON_INVALID(condition) ((void)sizeof((long)(condition)))
#define BUILD_BUG_ON_ZERO(condition) ((int)sizeof(struct { int : (-!!(condition)); }))
#define BUILD_BUG_ON_NOT_POWER_OF_2(value) BUILD_BUG_ON(((value) & ((value) - 1)) != 0)
/* Together with an else that belongs to the caller's own if. */
#define for_each_if(condition) if (!(condition)) {} else

#define offsetof(type, member) __builtin_offsetof(type, member)
#define container_of(pointer, type, member) \
	({ const volatile void *member_ = (pointer); (type *)((char *)member_ - offsetof(type, member)); })
#define sizeof_field(type, field) sizeof(((type *)0)->field)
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
#define MIN_T(type, a, b) ((type)(a) < (type)(b) ? (type)(a) : (type)(b))
#define MAX_T(type, a, b) ((type)(a) > (type)(b) ? (type)(a) : (type)(b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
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
#define EMSGSIZE 90
#define EPROTONOSUPPORT 93
#define EOPNOTSUPP 95
#define EADDRNOTAVAIL 99
#define ENETDOWN 100
#define ETIME 62
#define ECONNRESET 104
#define ENOBUFS 105
#define ETIMEDOUT 110
#define EALREADY 114
#define EPROBE_DEFER 517
#define ENOTSUPP 524
#define ECANCELED 125
/* Never leaves the kernel: a signal arrived while a request waited. */
#define ERESTARTSYS 512

#define MAX_ERRNO 4095
static inline void *ERR_PTR(long error)
{
	return (void *)error;
}
#define ERR_CAST(pointer) ((void *)(pointer))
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
#define le32_to_cpup(pointer) le32_to_cpu(*(pointer))
#define le16_to_cpup(pointer) le16_to_cpu(*(pointer))
#define be16_to_cpup(pointer) be16_to_cpu(*(pointer))
#define le16_to_cpus(pointer) ((void)(pointer))
#define be16_to_cpus(pointer) cpu_to_be16s(pointer)
#define cpu_to_be16s(pointer) ((void)(*(pointer) = htons(*(pointer))))
#define upper_32_bits(x) ((u32)((u64)(x) >> 32))
#define lower_32_bits(x) ((u32)(x))

/* A field of a register, described by its mask. */
#define FIELD_GET(mask, value) ((__typeof__(mask))(((value) & (mask)) / ((mask) & -(mask))))
#define FIELD_MAX(mask) FIELD_GET(mask, mask)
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
#define IS_BUILTIN(option) IS_ENABLED(option)
#define IS_REACHABLE(option) IS_ENABLED(option)
#define IS_MODULE(option) 0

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
struct va_format {
	const char *fmt;
	va_list *va;
};
int vsnprintf(char *to, size_t size, const char *format, __builtin_va_list list);

/* Named by headers that do not declare it. */
struct vm_area_struct;
#define DECLARE_DYNDBG_CLASSMAP(name, ...) struct ll_debug_classes_##name

/* One line for the supervisor's log. */
void ll_log(const char *format, ...) __printf(1, 2);
/* Ends the domain. The supervisor resets the device and takes everything back. */
void ll_panic(const char *reason) __noreturn;

/* One program: what one file exports the others can use. */
#define EXPORT_SYMBOL(name) extern __typeof__(name) name
#define EXPORT_SYMBOL_GPL(name) EXPORT_SYMBOL(name)
#define EXPORT_SYMBOL_NS_GPL(name, space) EXPORT_SYMBOL(name)
#define EXPORT_SYMBOL_IF_KUNIT(name) EXPORT_SYMBOL(name)
#define EXPORT_TRACEPOINT_SYMBOL(name) struct ll_trace_##name
#define VISIBLE_IF_KUNIT static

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
#define KERN_EMERG ""
#define KERN_ALERT ""
#define KERN_CRIT ""
#define KERN_ERR ""
#define KERN_WARNING ""
#define KERN_NOTICE ""
#define KERN_INFO ""
#define KERN_DEBUG ""
#define KERN_CONT ""
#define printk(...) ll_log(__VA_ARGS__)
#define WARN(condition, ...) \
	({ bool warn_ = !!(condition); if (unlikely(warn_)) ll_log("warning: " __VA_ARGS__); warn_; })
#define WARN_ONCE(condition, ...) \
	({ static bool said_; bool warn_ = !!(condition); \
	   if (unlikely(warn_) && !said_) { said_ = true; ll_log("warning: " __VA_ARGS__); } warn_; })
#define dump_stack() ll_log("a call trace was asked for")
/* Nobody looks at this one from a stopped machine. */
#define oops_in_progress 0
#define in_dbg_master() 0
#define irqs_disabled() 0
#define xen_domain() 0
#define xen_pv_domain() 0
#define cc_platform_has(what) false
#define pr_err(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
#define pr_warn(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
#define pr_notice(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
#define pr_info(format, ...) ll_log(pr_fmt(format) __VA_OPT__(,) __VA_ARGS__)
/* Checked by the compiler, never printed. */
#define pr_debug(...) do { if (0) ll_log(__VA_ARGS__); } while (0)

#endif
