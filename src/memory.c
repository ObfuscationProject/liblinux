/* SPDX-License-Identifier: MIT */
/*
 * One granted range, whose first pages hold the page table. Blocks up to half a page come
 * from pages of one size, aligned to that size. Larger ones take whole pages, aligned to their
 * size from the start of the range: a block of 64 KiB or less never crosses a run of device memory.
 */
#include "runtime.h"

#define SMALLEST_SHIFT 5
#define CLASSES 7
#define SLAB BIT(31)

struct free_block {
	struct free_block *next;
};

static char *pages_base;
static struct page *table;
static unsigned int page_count, pages_used;
/* Per size, the pages with a free block. */
static struct page *partial[CLASSES];

/* The order of a page with small blocks holds a mark, the blocks in use and their size. */
static unsigned int slab_class(const struct page *page)
{
	return page->order & 0xff;
}
static unsigned int slab_blocks(const struct page *page)
{
	return (page->order >> 8) & 0xff;
}

void ll_heap_init(void *base, size_t size)
{
	const uintptr_t start = ALIGN((uintptr_t)base, PAGE_SIZE);
	const size_t total = (size - (start - (uintptr_t)base)) / PAGE_SIZE;
	const size_t head = DIV_ROUND_UP(total * sizeof(struct page), PAGE_SIZE);

	BUG_ON(total <= head);
	table = (struct page *)start;
	pages_base = (char *)start;
	page_count = (unsigned int)total;
	pages_used = 0;
	memset(table, 0, page_count * sizeof(struct page));
	for (size_t i = 0; i < head; ++i)
		table[i].head = &table[i];
	memset(partial, 0, sizeof(partial));
}

size_t ll_heap_used(void)
{
	return pages_used * PAGE_SIZE;
}

void *page_address(const struct page *page)
{
	return pages_base + (size_t)(page - table) * PAGE_SIZE;
}

bool ll_page_in_heap(const struct page *page)
{
	return page >= table && page < table + page_count;
}

struct page *virt_to_page(const void *address)
{
	const size_t index = (size_t)((const char *)address - pages_base) / PAGE_SIZE;

	BUG_ON((const char *)address < pages_base || index >= page_count || !table[index].head);
	return &table[index];
}

struct page *ll_alloc_pages(gfp_t flags, unsigned int order)
{
	const unsigned int count = 1u << order;

	for (unsigned int first = 0; first + count <= page_count; first += count) {
		unsigned int i = 0;

		while (i < count && !table[first + i].head)
			++i;
		if (i < count)
			continue;
		for (i = 0; i < count; ++i)
			table[first + i].head = &table[first];
		table[first].order = order;
		table[first].private = 0;
		refcount_set(&table[first].count, 1);
		pages_used += count;
		if (flags & __GFP_ZERO)
			memset(page_address(&table[first]), 0, count * PAGE_SIZE);
		return &table[first];
	}
	return NULL;
}

static void release(struct page *page)
{
	const unsigned int count = 1u << page->order;

	for (unsigned int i = 0; i < count; ++i)
		page[i].head = NULL;
	pages_used -= count;
}

void get_page(struct page *page)
{
	refcount_inc(&page->head->count);
}

/* A receive ring can reserve a batch of references and hand them out one by one. */
void page_ref_add(struct page *page, int count)
{
	page = page->head;
	BUG_ON(!page || page->order & SLAB || count <= 0);
	BUG_ON(atomic_add_return(count, &page->count.refs) <= count);
}

void __page_frag_cache_drain(struct page *page, unsigned int count)
{
	int left;

	page = page->head;
	BUG_ON(!page || page->order & SLAB || !count || count > INT_MAX);
	left = atomic_add_return(-(int)count, &page->count.refs);
	BUG_ON(left < 0);
	if (!left)
		release(page);
}

void put_page(struct page *page)
{
	__page_frag_cache_drain(page, 1);
}

void __free_pages(struct page *page, unsigned int order)
{
	BUG_ON(page->head != page || page->order != order);
	put_page(page);
}

void *ll_alloc(size_t size, gfp_t flags)
{
	unsigned int class = 0;
	struct page *page;
	void *block;

	if (size > PAGE_SIZE / 2) {
		unsigned int order = 0;

		if (size > (size_t)page_count * PAGE_SIZE)
			return NULL;
		while ((PAGE_SIZE << order) < size)
			++order;
		page = ll_alloc_pages(flags, order);
		return page ? page_address(page) : NULL;
	}
	while ((1ul << (SMALLEST_SHIFT + class)) < size)
		++class;
	page = partial[class];
	if (!page) {
		const size_t bytes = 1ul << (SMALLEST_SHIFT + class);
		struct free_block *list = NULL;
		char *start;

		page = ll_alloc_pages(0, 0);
		if (!page)
			return NULL;
		start = page_address(page);
		for (size_t at = PAGE_SIZE; at; at -= bytes) {
			struct free_block *item = (struct free_block *)(start + at - bytes);

			item->next = list;
			list = item;
		}
		page->order = SLAB | class;
		page->free = list;
		page->next = NULL;
		partial[class] = page;
	}
	block = page->free;
	page->free = page->free->next;
	page->order += 1u << 8;
	if (!page->free)
		partial[class] = page->next;
	if (flags & __GFP_ZERO)
		memset(block, 0, 1ul << (SMALLEST_SHIFT + class));
	return block;
}

size_t ll_alloc_size(const void *memory)
{
	const struct page *page = virt_to_page(memory)->head;

	return page->order & SLAB ? 1ul << (SMALLEST_SHIFT + slab_class(page)) : PAGE_SIZE << page->order;
}

void kfree(const void *memory)
{
	struct free_block *block = (struct free_block *)memory;
	struct page *page, **link;
	unsigned int class;

	if (!memory)
		return;
	page = virt_to_page(memory)->head;
	if (!(page->order & SLAB)) {
		BUG_ON(memory != page_address(page));
		put_page(page);
		return;
	}
	class = slab_class(page);
	BUG_ON(((uintptr_t)memory & ((1ul << (SMALLEST_SHIFT + class)) - 1)) || !slab_blocks(page));
	if (!page->free) {
		page->next = partial[class];
		partial[class] = page;
	}
	block->next = page->free;
	page->free = block;
	page->order -= 1u << 8;
	if (slab_blocks(page))
		return;
	for (link = &partial[class]; *link != page; link = &(*link)->next)
		BUG_ON(!*link);
	*link = page->next;
	page->order = 0;
	release(page);
}

void *kmemdup(const void *from, size_t size, gfp_t flags)
{
	void *copy = kmalloc(size, flags);

	if (copy)
		memcpy(copy, from, size);
	return copy;
}

char *kstrdup(const char *text, gfp_t flags)
{
	return text ? kmemdup(text, strlen(text) + 1, flags) : NULL;
}

/*
 * A shared page serves several buffers. Its owner starts over once all of them are gone. Without
 * memory for the next page the owner keeps the one it has: virtio_net finds its mapping through it.
 */
bool skb_page_frag_refill(unsigned int size, struct page_frag *frag, gfp_t flags)
{
	if (frag->page) {
		if (atomic_read(&frag->page->count.refs) == 1) {
			frag->offset = 0;
			if (size <= frag->size)
				return true;
		}
		if (frag->offset + size <= frag->size)
			return true;
	}
	for (unsigned int order = 3; order-- && size <= PAGE_SIZE << order;) {
		struct page *page = ll_alloc_pages(flags, order);

		if (!page)
			continue;
		if (frag->page)
			put_page(frag->page);
		*frag = (struct page_frag){ .page = page, .size = PAGE_SIZE << order };
		return true;
	}
	return false;
}

void *napi_alloc_frag(unsigned int size)
{
	static struct page_frag cache;
	void *data;

	size = SKB_DATA_ALIGN(size);
	if (!skb_page_frag_refill(size, &cache, GFP_ATOMIC))
		return NULL;
	data = (char *)page_address(cache.page) + cache.offset;
	cache.offset += size;
	get_page(cache.page);
	return data;
}

void sg_init_table(struct scatterlist *list, unsigned int count)
{
	memset(list, 0, count * sizeof(*list));
	list[count - 1].last = true;
}

void sg_set_buf(struct scatterlist *entry, const void *data, unsigned int length)
{
	struct page *page = virt_to_page(data);

	sg_set_page(entry, page, length, offset_in_page(data));
}

void sg_init_one(struct scatterlist *entry, const void *data, unsigned int length)
{
	sg_init_table(entry, 1);
	sg_set_buf(entry, data, length);
}
