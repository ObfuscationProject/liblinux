/* SPDX-License-Identifier: MIT */
/* Heap, pages, fragments, scatterlists and DMA directions. */
#ifndef LL_MEM_H
#define LL_MEM_H

#include "sync.h"

#define PAGE_SHIFT 12
#define PAGE_SIZE 4096ul
#define PAGE_ALIGN(x) ALIGN(x, PAGE_SIZE)

#define GFP_ATOMIC 0x1u
#define GFP_KERNEL 0x2u
#define __GFP_ZERO 0x100u
#define __GFP_NOWARN 0x200u
#define __GFP_COMP 0x400u
#define __GFP_ACCOUNT 0u
/* Running out ends the domain. */
#define __GFP_NOFAIL 0x1000u
#define GFP_KERNEL_ACCOUNT GFP_KERNEL
#define ARCH_KMALLOC_MINALIGN 16
/* Devices see the caches, so a buffer may share a line with other data. */
#define ARCH_DMA_MINALIGN 8

/* Memory comes only from what the supervisor granted. Running out returns NULL. */
void *ll_alloc(size_t size, gfp_t flags);
void kfree(const void *memory);
size_t ll_alloc_size(const void *memory);
static inline void *kmalloc(size_t size, gfp_t flags)
{
	return ll_alloc(size, flags);
}
static inline void *kzalloc(size_t size, gfp_t flags)
{
	return ll_alloc(size, flags | __GFP_ZERO);
}
static inline void *kcalloc(size_t count, size_t size, gfp_t flags)
{
	return ll_alloc(ll_struct_bytes(0, size, count), flags | __GFP_ZERO);
}
#define kmalloc_array(count, size, flags) kmalloc(ll_struct_bytes(0, size, count), flags)
#define vmalloc_array(count, size) kmalloc_array(count, size, GFP_KERNEL)
#define vmalloc(size) kmalloc(size, GFP_KERNEL)
#define vzalloc(size) kzalloc(size, GFP_KERNEL)
#define vfree(memory) kfree(memory)
char *kstrdup(const char *text, gfp_t flags);
void *kmemdup(const void *from, size_t size, gfp_t flags);
#define kvcalloc(count, size, flags) kcalloc(count, size, flags)
#define kvzalloc(size, flags) kzalloc(size, flags)
#define kvfree(memory) kfree(memory)
#define kvzalloc_objs(object, count, ...) \
	((__typeof__(object) *)kcalloc(count, sizeof(object), GFP_KERNEL __VA_OPT__(* 0 + (__VA_ARGS__))))

/* Released at the end of the scope: DEFINE_FREE in Linux, a cleanup function here. */
static inline void ll_free_kfree(void *variable)
{
	kfree(*(void **)variable);
}
#define __free(name) __attribute__((cleanup(ll_free_##name)))
#define no_free_ptr(pointer) ({ __auto_type kept_ = (pointer); (pointer) = NULL; kept_; })

struct page {
	refcount_t count;
	/* The first page of its allocation, and the size of that allocation. */
	struct page *head;
	unsigned int order;
	unsigned long private;
	/* For the allocator of small blocks. */
	struct free_block *free;
	struct page *next;
};
#define page_count(page) atomic_read(&(page)->head->count.refs)
#define page_ref_count(page) page_count(page)
#define page_to_nid(page) ((void)(page), 0)
#define numa_mem_id() 0

struct page *ll_alloc_pages(gfp_t flags, unsigned int order);
#define alloc_pages(flags, order) ll_alloc_pages(flags, order)
#define alloc_page(flags) ll_alloc_pages(flags, 0)
/* Other pages belong to a buffer. */
bool ll_page_in_heap(const struct page *page);
void __free_pages(struct page *page, unsigned int order);
#define __free_page(page) __free_pages(page, 0)
void page_ref_add(struct page *page, int count);
void __page_frag_cache_drain(struct page *page, unsigned int count);
void get_page(struct page *page);
void put_page(struct page *page);
void *page_address(const struct page *page);
struct page *virt_to_page(const void *address);
static inline struct page *virt_to_head_page(const void *address)
{
	return virt_to_page(address)->head;
}
#define page_is_pfmemalloc(page) ((void)(page), false)
#define offset_in_page(address) ((unsigned long)(address) & (PAGE_SIZE - 1))

struct page_frag {
	struct page *page;
	u32 offset, size;
};
bool skb_page_frag_refill(unsigned int size, struct page_frag *frag, gfp_t flags);
/* A piece of a shared page for received data, given back with put_page on its head. */
void *napi_alloc_frag(unsigned int size);

struct scatterlist {
	struct page *page;
	unsigned int offset, length;
	dma_addr_t dma_address;
	bool last;
};
void sg_init_table(struct scatterlist *list, unsigned int count);
static inline void sg_set_page(struct scatterlist *entry, struct page *page, unsigned int length, unsigned int offset)
{
	entry->page = page;
	entry->offset = offset;
	entry->length = length;
}
void sg_set_buf(struct scatterlist *entry, const void *data, unsigned int length);
void sg_init_one(struct scatterlist *entry, const void *data, unsigned int length);
static inline void *sg_virt(const struct scatterlist *entry)
{
	return (char *)page_address(entry->page) + entry->offset;
}
#define sg_page(entry) ((entry)->page)
#define sg_dma_address(entry) ((entry)->dma_address)
#define sg_dma_len(entry) ((entry)->length)
#define sg_next(entry) ((entry)->last ? NULL : (entry) + 1)

enum dma_data_direction {
	DMA_BIDIRECTIONAL,
	DMA_TO_DEVICE,
	DMA_FROM_DEVICE,
	DMA_NONE,
};
#define DMA_ATTR_SKIP_CPU_SYNC BIT(0)

#endif
