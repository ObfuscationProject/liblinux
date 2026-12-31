/* SPDX-License-Identifier: MIT */
/* Tables from numbers to pointers. */
#include <ll/idr.h>

#define BITS 6u
#define FANOUT 64u
#define LEVELS_MAX 11u

struct ll_index_node {
	/* Slots that lead to an entry, and slots without any room below them. */
	u64 used, full;
	void *slot[FANOUT];
};

char ll_index_reserved[1];

static unsigned int slot_of(unsigned long at, unsigned int level)
{
	return (unsigned int)(at >> (BITS * (level - 1))) % FANOUT;
}

static bool beyond(const struct ll_index *index, unsigned long at)
{
	return index->levels < LEVELS_MAX && at >> (BITS * index->levels);
}

void *ll_index_load(const struct ll_index *index, unsigned long at)
{
	void *found = index->top;

	if (beyond(index, at))
		return NULL;
	for (unsigned int level = index->levels; level && found; --level)
		found = ((struct ll_index_node *)found)->slot[slot_of(at, level)];
	return found;
}

static int put(struct ll_index_node **place, unsigned int level, unsigned long at, void *value)
{
	const unsigned int slot = slot_of(at, level);
	struct ll_index_node *node = *place;
	int result = 0;
	bool full = true;

	if (!node) {
		node = kzalloc(sizeof(*node), GFP_ATOMIC);
		if (!node)
			return -ENOMEM;
		*place = node;
	}
	if (level == 1) {
		node->slot[slot] = value;
	} else {
		result = put((struct ll_index_node **)&node->slot[slot], level - 1, at, value);
		if (!result)
			full = !~((struct ll_index_node *)node->slot[slot])->full;
	}
	if (!result) {
		node->used |= BIT_ULL(slot);
		if (full)
			node->full |= BIT_ULL(slot);
	} else if (!node->used) {
		kfree(node);
		*place = NULL;
	}
	return result;
}

int ll_index_store(struct ll_index *index, unsigned long at, void *value)
{
	BUG_ON(!value);
	if (!index->top)
		index->levels = 1;
	while (beyond(index, at)) {
		struct ll_index_node *above;

		if (!index->top) {
			++index->levels;
			continue;
		}
		above = kzalloc(sizeof(*above), GFP_ATOMIC);
		if (!above)
			return -ENOMEM;
		above->slot[0] = index->top;
		above->used = 1;
		above->full = !~index->top->full;
		index->top = above;
		++index->levels;
	}
	return put(&index->top, index->levels, at, value);
}

static void *cut(struct ll_index_node **place, unsigned int level, unsigned long at)
{
	const unsigned int slot = slot_of(at, level);
	struct ll_index_node *const node = *place;
	void *old;

	if (!node)
		return NULL;
	if (level == 1) {
		old = node->slot[slot];
		node->slot[slot] = NULL;
	} else {
		old = cut((struct ll_index_node **)&node->slot[slot], level - 1, at);
	}
	if (!old)
		return NULL;
	node->full &= ~BIT_ULL(slot);
	if (!node->slot[slot])
		node->used &= ~BIT_ULL(slot);
	if (!node->used) {
		kfree(node);
		*place = NULL;
	}
	return old;
}

void *ll_index_erase(struct ll_index *index, unsigned long at)
{
	return beyond(index, at) || !index->top ? NULL : cut(&index->top, index->levels, at);
}

static bool search(const struct ll_index_node *node, unsigned int level, bool used, unsigned long *at)
{
	for (;;) {
		const unsigned int slot = slot_of(*at, level), shift = BITS * (level - 1);
		const u64 fits = (used ? node->used : ~node->full) & (~0ull << slot);
		unsigned int next;

		if (!fits)
			return false;
		next = (unsigned int)__builtin_ctzll(fits);
		if (next != slot)
			*at = (*at >> shift >> BITS << BITS | next) << shift;
		if (level == 1 || !node->slot[next] || search(node->slot[next], level - 1, used, at))
			return true;
		if (next == FANOUT - 1)
			return false;
		*at = (*at >> shift >> BITS << BITS | (next + 1)) << shift;
	}
}

bool ll_index_next(const struct ll_index *index, unsigned long *at)
{
	return index->top && !beyond(index, *at) && search(index->top, index->levels, true, at);
}

bool ll_index_free(const struct ll_index *index, unsigned long *at)
{
	if (!index->top || beyond(index, *at) || search(index->top, index->levels, false, at))
		return true;
	/* All numbers that this height has are taken. */
	if (index->levels >= LEVELS_MAX)
		return false;
	*at = 1ul << (BITS * index->levels);
	return true;
}

static void release(struct ll_index_node *node, unsigned int level)
{
	if (level > 1)
		for (unsigned int i = 0; i < FANOUT; ++i)
			if (node->slot[i])
				release(node->slot[i], level - 1);
	kfree(node);
}

void ll_index_destroy(struct ll_index *index)
{
	if (index->top)
		release(index->top, index->levels);
	*index = (struct ll_index){ NULL, 0 };
}

/* The first free number from low to high, now taken, or an error. */
static long take(struct ll_index *index, unsigned long low, unsigned long high, void *value)
{
	unsigned long at = low;

	if (low > high || !ll_index_free(index, &at) || at > high)
		return -ENOSPC;
	return ll_index_store(index, at, value) ? -ENOMEM : (long)at;
}

static void *outside(void *entry)
{
	return entry == ll_index_reserved ? NULL : entry;
}

static void *inside(void *pointer)
{
	return pointer ? pointer : ll_index_reserved;
}

int idr_alloc(struct idr *idr, void *pointer, int start, int end, gfp_t flags)
{
	(void)flags;
	if (start < 0)
		return -EINVAL;
	return (int)take(&idr->index, max((unsigned int)start, idr->base), end > 0 ? end - 1u : ~0u >> 1, inside(pointer));
}

int idr_alloc_cyclic(struct idr *idr, void *pointer, int start, int end, gfp_t flags)
{
	int id = idr_alloc(idr, pointer, max(start, (int)idr->next), end, flags);

	if (id == -ENOSPC && idr->next > (unsigned int)start)
		id = idr_alloc(idr, pointer, start, end, flags);
	if (id >= 0)
		idr->next = (unsigned int)id + 1 > ~0u >> 1 ? 0 : (unsigned int)id + 1;
	return id;
}

void *idr_find(const struct idr *idr, unsigned long id)
{
	return outside(ll_index_load(&idr->index, id));
}

void *idr_remove(struct idr *idr, unsigned long id)
{
	return outside(ll_index_erase(&idr->index, id));
}

void *idr_replace(struct idr *idr, void *pointer, unsigned long id)
{
	void *const old = ll_index_load(&idr->index, id);

	if (!old)
		return ERR_PTR(-ENOENT);
	BUG_ON(ll_index_store(&idr->index, id, inside(pointer)));
	return outside(old);
}

void *idr_get_next(struct idr *idr, int *id)
{
	for (unsigned long at = (unsigned int)*id; ll_index_next(&idr->index, &at); ++at) {
		void *const pointer = idr_find(idr, at);

		if (pointer) {
			*id = (int)at;
			return pointer;
		}
	}
	return NULL;
}

int idr_for_each(const struct idr *idr, int (*function)(int id, void *pointer, void *data), void *data)
{
	for (unsigned long at = 0; ll_index_next(&idr->index, &at); ++at) {
		void *const pointer = idr_find(idr, at);
		const int result = pointer ? function((int)at, pointer, data) : 0;

		if (result)
			return result;
	}
	return 0;
}

int ida_alloc_range(struct ida *ida, unsigned int low, unsigned int high, gfp_t flags)
{
	(void)flags;
	return (int)take(&ida->index, low, min(high, ~0u >> 1), ll_index_reserved);
}

void ida_free(struct ida *ida, unsigned int id)
{
	WARN_ON(!ll_index_erase(&ida->index, id));
}

void *xa_load(const struct xarray *xa, unsigned long at)
{
	return outside(ll_index_load(&xa->index, at));
}

void *xa_erase(struct xarray *xa, unsigned long at)
{
	return outside(ll_index_erase(&xa->index, at));
}

void *xa_store(struct xarray *xa, unsigned long at, void *entry, gfp_t flags)
{
	void *const old = xa_load(xa, at);

	(void)flags;
	if (!entry && !(xa->flags & XA_FLAGS_ALLOC))
		return xa_erase(xa, at);
	return ll_index_store(&xa->index, at, inside(entry)) ? ERR_PTR(-ENOMEM) : old;
}

int xa_alloc(struct xarray *xa, u32 *id, void *entry, struct xa_limit limit, gfp_t flags)
{
	const long found = take(&xa->index, max(limit.min, xa->flags >> 1), limit.max, inside(entry));

	(void)flags;
	if (found < 0)
		return found == -ENOSPC ? -EBUSY : (int)found;
	*id = (u32)found;
	return 0;
}

void *ll_xa_next(struct xarray *xa, unsigned long *at)
{
	for (; ll_index_next(&xa->index, at); ++*at) {
		void *const entry = xa_load(xa, *at);

		if (entry)
			return entry;
	}
	return NULL;
}
