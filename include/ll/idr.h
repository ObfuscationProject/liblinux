/* SPDX-License-Identifier: MIT */
/* Tables from numbers to pointers, which also give out free numbers. */
#ifndef LL_IDR_H
#define LL_IDR_H

#include "mem.h"

struct ll_index_node;
/* A tree with 64 branches per level. It only has the nodes that lead to an entry. */
struct ll_index {
	struct ll_index_node *top;
	unsigned int levels;
};
void *ll_index_load(const struct ll_index *index, unsigned long at);
/* 0 or -ENOMEM. The value may not be NULL. */
int ll_index_store(struct ll_index *index, unsigned long at, void *value);
/* The entry that was there. */
void *ll_index_erase(struct ll_index *index, unsigned long at);
/* The first entry, or the first number without one, at or after *at. */
bool ll_index_next(const struct ll_index *index, unsigned long *at);
bool ll_index_free(const struct ll_index *index, unsigned long *at);
void ll_index_destroy(struct ll_index *index);
/* Stands for an entry that is taken and has no pointer yet. */
extern char ll_index_reserved[];

struct idr {
	struct ll_index index;
	unsigned int base, next;
};
#define IDR_INIT(name) { .base = 0 }
#define DEFINE_IDR(name) struct idr name = IDR_INIT(name)
static inline void idr_init_base(struct idr *idr, int base)
{
	*idr = (struct idr){ .base = (unsigned int)base };
}
static inline void idr_init(struct idr *idr)
{
	idr_init_base(idr, 0);
}
/* The lowest free number from start to end - 1. Without an end for zero or less. */
int idr_alloc(struct idr *idr, void *pointer, int start, int end, gfp_t flags);
/* Goes on after the last number, and starts over at the end. */
int idr_alloc_cyclic(struct idr *idr, void *pointer, int start, int end, gfp_t flags);
void *idr_find(const struct idr *idr, unsigned long id);
void *idr_remove(struct idr *idr, unsigned long id);
void *idr_replace(struct idr *idr, void *pointer, unsigned long id);
void *idr_get_next(struct idr *idr, int *id);
int idr_for_each(const struct idr *idr, int (*function)(int id, void *pointer, void *data), void *data);
static inline void idr_destroy(struct idr *idr)
{
	ll_index_destroy(&idr->index);
}
static inline bool idr_is_empty(const struct idr *idr)
{
	return !idr->index.top;
}
#define idr_for_each_entry(idr, entry, id) \
	for ((id) = 0; ((entry) = idr_get_next(idr, &(id))) != NULL; ++(id))
/* An allocation under a spinlock needs no preparation. */
#define idr_preload(flags) ((void)(flags))
#define idr_preload_end() barrier()

struct ida {
	struct ll_index index;
};
#define DEFINE_IDA(name) struct ida name = { { NULL, 0 } }
static inline void ida_init(struct ida *ida)
{
	*ida = (struct ida){ { NULL, 0 } };
}
int ida_alloc_range(struct ida *ida, unsigned int low, unsigned int high, gfp_t flags);
#define ida_alloc(ida, flags) ida_alloc_range(ida, 0, ~0u, flags)
#define ida_alloc_min(ida, low, flags) ida_alloc_range(ida, low, ~0u, flags)
#define ida_alloc_max(ida, high, flags) ida_alloc_range(ida, 0, high, flags)
void ida_free(struct ida *ida, unsigned int id);
static inline void ida_destroy(struct ida *ida)
{
	ll_index_destroy(&ida->index);
}
static inline bool ida_is_empty(const struct ida *ida)
{
	return !ida->index.top;
}

struct xarray {
	struct ll_index index;
	unsigned int flags;
};
struct xa_limit {
	u32 max, min;
};
#define XA_LIMIT(low, high) ((struct xa_limit){ .min = (low), .max = (high) })
#define xa_limit_32b XA_LIMIT(0, ~0u)
/* It gives out numbers. One that holds no pointer stays taken until it is erased. */
#define XA_FLAGS_ALLOC 1u
/* The same without the number zero. */
#define XA_FLAGS_ALLOC1 3u
#define DEFINE_XARRAY_FLAGS(name, flags) struct xarray name = { { NULL, 0 }, flags }
#define DEFINE_XARRAY(name) DEFINE_XARRAY_FLAGS(name, 0)
#define DEFINE_XARRAY_ALLOC(name) DEFINE_XARRAY_FLAGS(name, XA_FLAGS_ALLOC)
static inline void xa_init_flags(struct xarray *xa, unsigned int flags)
{
	*xa = (struct xarray){ { NULL, 0 }, flags };
}
#define xa_init(xa) xa_init_flags(xa, 0)
#define xa_lock(xa) barrier()
#define xa_unlock(xa) barrier()
static inline bool xa_empty(const struct xarray *xa)
{
	return !xa->index.top;
}
#define xa_is_err(entry) IS_ERR(entry)
static inline int xa_err(const void *entry)
{
	return IS_ERR(entry) ? (int)PTR_ERR(entry) : 0;
}
void *xa_load(const struct xarray *xa, unsigned long at);
void *xa_erase(struct xarray *xa, unsigned long at);
/* The entry that was there, or an error. */
void *xa_store(struct xarray *xa, unsigned long at, void *entry, gfp_t flags);
int xa_alloc(struct xarray *xa, u32 *id, void *entry, struct xa_limit limit, gfp_t flags);
void *ll_xa_next(struct xarray *xa, unsigned long *at);
#define xa_for_each(xa, at, entry) for ((at) = 0; ((entry) = ll_xa_next(xa, &(at))) != NULL; ++(at))
static inline void xa_destroy(struct xarray *xa)
{
	ll_index_destroy(&xa->index);
}

#endif
