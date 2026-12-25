/* SPDX-License-Identifier: MIT */
/*
 * dcx_kernel.h: the part of the Linux kernel environment that AMD's Display Core (Linux 6.8,
 * drivers/gpu/drm/amd/display/{dc,dmub,modules}) uses, for a user-space build on Linux and macOS (x86-64).
 * Everything here is plain C11 + POSIX. Nothing in this file touches hardware.
 *
 * Time is virtual: udelay()/msleep() advance dcx_time_ns, they do not sleep (dcx_env.c).
 */
#ifndef DCX_KERNEL_H
#define DCX_KERNEL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <errno.h>
#ifndef EREMOTEIO		/* macOS has no such error */
#define EREMOTEIO 121
#endif
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- types ---------------------------------------------------------------------------------------------------- */
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;		/* unsigned long long in the kernel; same size, and the code mixes u64 * and uint64_t * */
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
typedef uint64_t __u64;
typedef int8_t __s8;
typedef int16_t __s16;
typedef int32_t __s32;
typedef int64_t __s64;
typedef uint16_t __le16, __be16;
typedef uint32_t __le32, __be32;
typedef uint64_t __le64, __be64;
typedef u64 dma_addr_t;
typedef u64 phys_addr_t;
typedef u64 resource_size_t;
typedef unsigned int gfp_t;
typedef s64 ktime_t;

/* ---- compiler ------------------------------------------------------------------------------------------------- */
#ifndef __packed
#define __packed __attribute__((__packed__))
#endif
#ifndef __aligned
#define __aligned(x) __attribute__((__aligned__(x)))
#endif
#ifndef __maybe_unused
#define __maybe_unused __attribute__((__unused__))
#endif
#ifndef __must_check
#define __must_check
#endif
#ifndef __always_inline
#define __always_inline inline __attribute__((__always_inline__))
#endif
#ifndef noinline
#define noinline __attribute__((__noinline__))
#endif
#define noinline_for_stack noinline
#define __iomem
#define __force
#define __user
#define __rcu
#define __init
#define __exit
#ifndef __printf
#define __printf(a, b) __attribute__((__format__(printf, a, b)))
#endif
#if !defined(__cplusplus) && !defined(fallthrough)
#if __has_attribute(__fallthrough__)
#define fallthrough __attribute__((__fallthrough__))
#else
#define fallthrough do {} while (0)
#endif
#endif
#ifndef likely
#define likely(x) __builtin_expect(!!(x), 1)
#endif
#ifndef unlikely
#define unlikely(x) __builtin_expect(!!(x), 0)
#endif
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, v) (*(volatile __typeof__(x) *)&(x) = (v))
#define barrier() __asm__ __volatile__("" : : : "memory")
#define mb() __sync_synchronize()
#define rmb() __sync_synchronize()
#define wmb() __sync_synchronize()
#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
#define MODULE_LICENSE(x)
#define MODULE_DESCRIPTION(x)
#define THIS_MODULE NULL
#define __stringify_1(x...) #x
#define __stringify(x...) __stringify_1(x)

/* ---- numbers -------------------------------------------------------------------------------------------------- */
#ifndef LLONG_MAX
#define LLONG_MAX 0x7fffffffffffffffLL
#endif
#ifndef LLONG_MIN
#define LLONG_MIN (-LLONG_MAX - 1LL)
#endif
#define U8_MAX ((u8)~0U)
#define U16_MAX ((u16)~0U)
#define U32_MAX ((u32)~0U)
#define U64_MAX ((u64)~0ULL)

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#ifndef container_of
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#endif
#define struct_size(p, member, n) (sizeof(*(p)) + (size_t)(n) * sizeof((p)->member[0]))
#define flex_array_size(p, member, n) ((size_t)(n) * sizeof((p)->member[0]))
#define BUILD_BUG_ON(c) ((void)sizeof(char[1 - 2 * !!(c)]))
#ifndef __cplusplus
#define static_assert _Static_assert
#endif

/* The kernel's min/max are type checked; these evaluate their arguments once, as the kernel's do. */
#undef min
#undef max
#define min(a, b) ({ __typeof__(a) _mna = (a); __typeof__(b) _mnb = (b); _mna < _mnb ? _mna : _mnb; })
#define max(a, b) ({ __typeof__(a) _mxa = (a); __typeof__(b) _mxb = (b); _mxa > _mxb ? _mxa : _mxb; })
#define min_t(t, a, b) ({ t _mta = (a); t _mtb = (b); _mta < _mtb ? _mta : _mtb; })
#define max_t(t, a, b) ({ t _mua = (a); t _mub = (b); _mua > _mub ? _mua : _mub; })
#define min3(a, b, c) min((__typeof__(a))min(a, b), c)
#define max3(a, b, c) max((__typeof__(a))max(a, b), c)
#define clamp(v, lo, hi) min((__typeof__(v))max(v, lo), hi)
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define clamp_val(v, lo, hi) clamp_t(__typeof__(v), v, lo, hi)
#define swap(a, b) do { __typeof__(a) _swt = (a); (a) = (b); (b) = _swt; } while (0)
/* abs() of the kernel is type generic (linux/math.h); C's abs() is int only. */
#undef abs
#define abs(x) ({ __typeof__(x) _abx = (x); _abx < 0 ? (__typeof__(x))-_abx : _abx; })

#define BIT(n) (1UL << (n))
#define BIT_ULL(n) (1ULL << (n))
#define GENMASK(h, l) (((~0UL) - (1UL << (l)) + 1) & (~0UL >> (63 - (h))))
#define __ALIGN_KERNEL_MASK(x, m) (((x) + (m)) & ~(m))
#ifndef ALIGN
#define ALIGN(x, a) __ALIGN_KERNEL_MASK(x, (__typeof__(x))(a) - 1)
#endif
#define round_up(x, y) ((((x) - 1) | ((__typeof__(x))((y) - 1))) + 1)
#define round_down(x, y) ((x) & ~((__typeof__(x))((y) - 1)))
#undef roundup
#define roundup(x, y) ({ __typeof__(y) _ruy = y; (((x) + (_ruy - 1)) / _ruy) * _ruy; })
#define rounddown(x, y) ({ __typeof__(x) _rdx = (x); _rdx - (_rdx % (y)); })
#ifndef DIV_ROUND_UP
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#endif
#define DIV_ROUND_CLOSEST(x, d) ({ __typeof__(x) _rcx = x; __typeof__(d) _rcd = d; \
	(((__typeof__(x))-1) > 0 || ((__typeof__(d))-1) > 0 || (((_rcx) > 0) == ((_rcd) > 0))) ? \
	(((_rcx) + ((_rcd) / 2)) / (_rcd)) : (((_rcx) - ((_rcd) / 2)) / (_rcd)); })
#define DIV_ROUND_UP_ULL(n, d) (((unsigned long long)(n) + (d) - 1) / (d))

/* linux/math64.h */
static inline u64 div_u64_rem(u64 n, u32 d, u32 *r) { *r = (u32)(n % d); return n / d; }
static inline s64 div_s64_rem(s64 n, s32 d, s32 *r) { *r = (s32)(n % d); return n / d; }
static inline u64 div64_u64_rem(u64 n, u64 d, u64 *r) { *r = n % d; return n / d; }
static inline u64 div64_u64(u64 n, u64 d) { return n / d; }
static inline s64 div64_s64(s64 n, s64 d) { return n / d; }
static inline u64 div_u64(u64 n, u32 d) { return n / d; }
static inline s64 div_s64(s64 n, s32 d) { return n / d; }
#define do_div(n, base) ({ uint32_t _dvb = (base); uint32_t _dvr = (uint32_t)(((uint64_t)(n)) % _dvb); \
	(n) = ((uint64_t)(n)) / _dvb; _dvr; })
static inline int ilog2(u64 v) { return 63 - __builtin_clzll(v); }
static inline unsigned int hweight32(u32 v) { return (unsigned int)__builtin_popcount(v); }
static inline unsigned int hweight8(u8 v) { return (unsigned int)__builtin_popcount(v); }
#define upper_32_bits(n) ((u32)(((n) >> 16) >> 16))
#define lower_32_bits(n) ((u32)((n) & 0xffffffff))

/* asm/byteorder.h: x86-64 is little endian (the only target of this build) */
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "little endian only"
#endif
#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN 1234
#endif
#ifdef __BIG_ENDIAN		/* glibc defines both; the kernel defines only the one that applies */
#undef __BIG_ENDIAN
#endif
#define cpu_to_le16(x) ((__le16)(x))
#define cpu_to_le32(x) ((__le32)(x))
#define cpu_to_le64(x) ((__le64)(x))
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define le64_to_cpu(x) ((u64)(x))
#define cpu_to_be16(x) ((__be16)__builtin_bswap16((u16)(x)))
#define cpu_to_be32(x) ((__be32)__builtin_bswap32((u32)(x)))
#define be16_to_cpu(x) ((u16)__builtin_bswap16((u16)(x)))
#define be32_to_cpu(x) ((u32)__builtin_bswap32((u32)(x)))
static inline void le16_add_cpu(__le16 *v, u16 a) { *v = (__le16)(*v + a); }

/* ---- memory ---------------------------------------------------------------------------------------------------- */
#define GFP_KERNEL 0u
#define GFP_ATOMIC 1u
#define __GFP_ZERO 0x100u
#ifndef PAGE_SIZE
#define PAGE_SIZE 4096UL
#endif
#ifndef PAGE_SHIFT
#define PAGE_SHIFT 12
#endif
static inline void *kzalloc(size_t n, gfp_t f) { (void)f; return calloc(1, n ? n : 1); }
/* kmalloc returns memory with unknown contents. 0xA5 makes a read of it visible instead of silently zero. */
static inline void *kmalloc(size_t n, gfp_t f) { void *p = malloc(n ? n : 1); (void)f; if (p) memset(p, 0xA5, n); return p; }
static inline void *kcalloc(size_t c, size_t n, gfp_t f) { (void)f; return calloc(c ? c : 1, n ? n : 1); }
static inline void *kvzalloc(size_t n, gfp_t f) { return kzalloc(n, f); }
static inline void *kvmalloc(size_t n, gfp_t f) { return kmalloc(n, f); }
static inline void *kvcalloc(size_t c, size_t n, gfp_t f) { return kcalloc(c, n, f); }
static inline void *kmalloc_array(size_t c, size_t n, gfp_t f) { return kmalloc(c * n, f); }
static inline void kfree(const void *p) { free((void *)(uintptr_t)p); }
static inline void kvfree(const void *p) { free((void *)(uintptr_t)p); }
static inline void *krealloc(const void *p, size_t n, gfp_t f) { (void)f; return realloc((void *)(uintptr_t)p, n ? n : 1); }
static inline void *kmemdup(const void *s, size_t n, gfp_t f) { void *p = malloc(n ? n : 1); (void)f; if (p) memcpy(p, s, n); return p; }

/* ---- locks, reference counts, lists: single threaded ------------------------------------------------------------ */
struct mutex { int locked; };
static inline void mutex_init(struct mutex *m) { m->locked = 0; }
static inline void mutex_lock(struct mutex *m) { m->locked++; }
static inline void mutex_unlock(struct mutex *m) { m->locked--; }
static inline void mutex_destroy(struct mutex *m) { (void)m; }
typedef struct { int locked; } spinlock_t;
typedef struct { int counter; } atomic_t;
#define atomic_read(v) ((v)->counter)
#define atomic_set(v, i) ((v)->counter = (i))
struct kref { int refs; };
static inline void kref_init(struct kref *k) { k->refs = 1; }
static inline void kref_get(struct kref *k) { k->refs++; }
static inline int kref_put(struct kref *k, void (*rel)(struct kref *)) { if (--k->refs == 0) { rel(k); return 1; } return 0; }
struct list_head { struct list_head *next, *prev; };
struct work_struct { void (*func)(struct work_struct *); };
struct device { void *priv; };

/* ---- time ------------------------------------------------------------------------------------------------------- */
extern u64 dcx_time_ns(void);			/* the virtual clock */
extern void dcx_delay_ns(u64 ns, const char *func, int line);
#define udelay(us) dcx_delay_ns((u64)(us) * 1000ull, __func__, __LINE__)
#define ndelay(ns) dcx_delay_ns((u64)(ns), __func__, __LINE__)
#define mdelay(ms) dcx_delay_ns((u64)(ms) * 1000000ull, __func__, __LINE__)
#define msleep(ms) dcx_delay_ns((u64)(ms) * 1000000ull, __func__, __LINE__)
#define usleep_range(a, b) dcx_delay_ns((u64)(a) * 1000ull, __func__, __LINE__)
#define fsleep(us) dcx_delay_ns((u64)(us) * 1000ull, __func__, __LINE__)
#define HZ 1000
static inline ktime_t ktime_get(void) { return (ktime_t)dcx_time_ns(); }
static inline u64 ktime_get_raw_ns(void) { return dcx_time_ns(); }
#define jiffies ((unsigned long)(dcx_time_ns() / 1000000ull))

/* ---- messages --------------------------------------------------------------------------------------------------- */
enum { DCX_LOG_ERR = 0, DCX_LOG_WARN = 1, DCX_LOG_INFO = 2, DCX_LOG_DBG = 3 };
extern void dcx_log(int level, const char *func, int line, const char *fmt, ...) __attribute__((__format__(printf, 4, 5)));
#define pr_err(fmt, ...) dcx_log(DCX_LOG_ERR, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define pr_warn(fmt, ...) dcx_log(DCX_LOG_WARN, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define pr_info(fmt, ...) dcx_log(DCX_LOG_INFO, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define pr_debug(fmt, ...) dcx_log(DCX_LOG_DBG, __func__, __LINE__, fmt, ##__VA_ARGS__)
#define KERN_ERR
#define KERN_WARNING
#define KERN_INFO
#define KERN_DEBUG
#define printk(fmt, ...) dcx_log(DCX_LOG_INFO, __func__, __LINE__, fmt, ##__VA_ARGS__)

extern int dcx_warn_on(const char *file, const char *func, int line, const char *expr);
/* WARN_ON_ONCE is counted and printed once per site (dcx_env.c): an ASSERT of DC that fires is part of the result. */
#define WARN_ON(c) ({ int _wc = !!(c); if (_wc) dcx_warn_on(__FILE__, __func__, __LINE__, #c); _wc; })
#define WARN_ON_ONCE(c) ({ int _wc = !!(c); if (_wc) dcx_warn_on(__FILE__, __func__, __LINE__, #c); _wc; })
#define WARN(c, ...) WARN_ON(c)
#define WARN_ONCE(c, ...) WARN_ON(c)
#define BUG_ON(c) do { if (c) { dcx_warn_on(__FILE__, __func__, __LINE__, "BUG: " #c); abort(); } } while (0)

static inline const char *str_yes_no(bool v) { return v ? "yes" : "no"; }
#define IS_ENABLED(x) 0

#ifdef __cplusplus
}
#endif
#endif /* DCX_KERNEL_H */
