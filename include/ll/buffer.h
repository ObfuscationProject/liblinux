/* SPDX-License-Identifier: MIT */
/*
 * Memory for buffers. It belongs to the supervisor, which gives it out in sets of pages, shows
 * a set to the domain on request and maps it into programs. A struct page then only names a
 * place in its set. Lists of pages for a device, and descriptions of a program's mapping.
 */
#ifndef LL_BUFFER_H
#define LL_BUFFER_H

#include "lock.h"
#include "mem.h"

typedef unsigned long pgoff_t;
typedef unsigned long vm_flags_t;
typedef unsigned int vm_fault_t;

struct ll_buffer {
	struct list_head entry;
	unsigned long count;
	/* The supervisor's name for the set. */
	u32 id;
	/* Where the domain sees it, and how often that was asked for. */
	void *view;
	unsigned int views, view_type;
	struct page *pages;
	dma_addr_t bus[];
};
/* NULL without memory. The pages are zero. */
struct ll_buffer *ll_buffer_alloc(unsigned long pages);
void ll_buffer_free(struct ll_buffer *buffer);
/* What the exchange or a model provides for the two. */
int ll_pages_get(struct ll_buffer *buffer);
void ll_pages_put(struct ll_buffer *buffer);
void *ll_pages_map(struct ll_buffer *buffer, unsigned int type);
void ll_pages_unmap(struct ll_buffer *buffer);

struct address_space {
	struct ll_buffer *buffer;
	unsigned long pages;
	gfp_t gfp;
};
struct file;
struct vfsmount;
struct folio {
	struct page page;
};
#define GFP_USER GFP_KERNEL
#define GFP_HIGHUSER GFP_KERNEL
#define GFP_NOWAIT GFP_ATOMIC
#define __GFP_NORETRY 0u
#define __GFP_RETRY_MAYFAIL 0u
#define __GFP_RECLAIMABLE 0u
#define __GFP_HIGHMEM 0u
#define __GFP_RECLAIM 0u
#define __GFP_DMA32 0x800u
#define __GFP_THISNODE 0u
#define VM_NORESERVE 0x00200000ul
struct file *shmem_file_setup(const char *name, loff_t size, unsigned long flags);
struct file *shmem_file_setup_with_mnt(struct vfsmount *mount, const char *name, loff_t size, unsigned long flags);
struct folio *shmem_read_folio_gfp(struct address_space *space, pgoff_t index, gfp_t flags);
#define shmem_read_mapping_page(space, index) (&shmem_read_folio_gfp(space, index, GFP_KERNEL)->page)
void ll_shmem_truncate(struct address_space *space, loff_t from, loff_t to);
#define shmem_truncate_range(inode, from, to) ll_shmem_truncate((inode)->i_mapping, from, to)
#define mapping_gfp_mask(space) ((space)->gfp)
#define mapping_set_gfp_mask(space, mask) ((void)((space)->gfp = (mask)))
#define mapping_gfp_constraint(space, mask) ((space)->gfp & (mask))
/* Nothing is ever moved to a disk. */
#define invalidate_mapping_pages(space, first, last) ((void)(space), (void)(first), (void)(last), 0ul)
#define mapping_set_unevictable(space) ((void)(space))
#define mapping_clear_unevictable(space) ((void)(space))
#define unmap_mapping_range(space, from, size, all) ((void)(space), ll_unmap_programs(space, from, size))
void ll_unmap_programs(struct address_space *space, loff_t from, loff_t size);

/* Each page is a folio of its own. */
#define page_folio(at) ((struct folio *)(at))
#define folio_page(folio, index) ((void)(index), &(folio)->page)
#define folio_file_page(folio, index) folio_page(folio, index)
#define folio_nr_pages(folio) ((void)(folio), 1ul)
phys_addr_t ll_page_bus(const struct page *page);
#define page_to_phys(page) ll_page_bus(page)
/* A page of a set has a number that names both. Only mappings of programs use such numbers. */
unsigned long ll_page_frame(const struct page *page);
#define page_to_pfn(page) ll_page_frame(page)
#define LL_FRAME_SET BIT_ULL(51)
#define LL_FRAME_PAGES 20
#define folio_pfn(folio) page_to_pfn(&(folio)->page)
#define folio_mark_dirty(folio) ((void)(folio))
#define folio_mark_accessed(folio) ((void)(folio))
struct folio_batch {
	unsigned char nr;
};
#define folio_batch_init(batch) ((void)((batch)->nr = 0))
#define folio_batch_count(batch) ((unsigned int)(batch)->nr)
/* The pages stay in their file until it goes away, so nothing has to be given back. */
static inline unsigned int folio_batch_add(struct folio_batch *batch, struct folio *folio)
{
	(void)folio;
	return 255u - batch->nr++;
}
#define check_move_unevictable_folios(batch) ((void)(batch))
#define __folio_batch_release(batch) folio_batch_init(batch)

typedef struct {
	unsigned int type;
} pgprot_t;
#define LL_MEMORY_CACHED 0u
#define LL_MEMORY_COMBINED 1u
#define LL_MEMORY_DEVICE 2u
#define PAGE_KERNEL ((pgprot_t){ LL_MEMORY_CACHED })
static inline pgprot_t pgprot_writecombine(pgprot_t protection)
{
	(void)protection;
	return (pgprot_t){ LL_MEMORY_COMBINED };
}
static inline pgprot_t pgprot_noncached(pgprot_t protection)
{
	(void)protection;
	return (pgprot_t){ LL_MEMORY_DEVICE };
}
#define pgprot_decrypted(protection) (protection)
#define VM_MAP 4u
#define VM_IOREMAP 1u
/* All pages of one set, in their order. */
void *vmap(struct page **pages, unsigned int count, unsigned long flags, pgprot_t protection);
void vunmap(const void *address);
#define kmap_local_page(page) ll_page_view(page)
#define kunmap_local(address) barrier()
#define kmap_atomic(page) ll_page_view(page)
#define kunmap_atomic(address) barrier()
#define kmap(page) ll_page_view(page)
#define kunmap(page) barrier()
#define kmap_local_page_try_from_panic(page) ((void)(page), (void *)NULL)
#define kmap_local_page_prot(page, protection) ((void)(protection), ll_page_view(page))
/* A page of the heap, or of a set that is mapped now. */
void *ll_page_view(struct page *page);
/* Larger blocks are not always in one piece for a device. */
#define is_vmalloc_addr(address) (ll_alloc_size(address) > PAGE_SIZE)
#define vmalloc_to_page(address) virt_to_page(address)

struct sg_table {
	struct scatterlist *sgl;
	unsigned int nents, orig_nents;
};
int sg_alloc_table(struct sg_table *table, unsigned int count, gfp_t flags);
void sg_free_table(struct sg_table *table);
int sg_alloc_table_from_pages_segment(struct sg_table *table, struct page **pages, unsigned int count,
				      unsigned int offset, unsigned long size, unsigned int longest, gfp_t flags);
int sg_nents_for_len(struct scatterlist *list, u64 size);
#define sg_phys(entry) (ll_page_bus((entry)->page) + (entry)->offset)
#define for_each_sg(list, entry, count, index) \
	for ((index) = 0, (entry) = (list); (index) < (count); ++(index), (entry) = sg_next(entry))
#define for_each_sgtable_sg(table, entry, index) for_each_sg((table)->sgl, entry, (table)->orig_nents, index)
#define for_each_sgtable_dma_sg(table, entry, index) for_each_sg((table)->sgl, entry, (table)->nents, index)
struct sg_page_iter {
	struct scatterlist *sg;
	unsigned int sg_pgoffset;
	bool started;
};
struct sg_dma_page_iter {
	struct sg_page_iter base;
};
bool ll_sg_next_page(struct sg_page_iter *at, struct scatterlist *list);
#define ll_sg_page_at(page, index) ((page) + (index))
#define sg_page_iter_page(at) ll_sg_page_at((at)->sg->page, (at)->sg_pgoffset)
#define sg_page_iter_dma_address(at) ((at)->base.sg->dma_address + ((dma_addr_t)(at)->base.sg_pgoffset << PAGE_SHIFT))
#define for_each_sgtable_page(table, at, first) \
	for (*(at) = (struct sg_page_iter){ 0 }; (void)(first), ll_sg_next_page(at, (table)->sgl);)
#define for_each_sgtable_dma_page(table, at, first) \
	for (*(at) = (struct sg_dma_page_iter){ 0 }; (void)(first), ll_sg_next_page(&(at)->base, (table)->sgl);)
struct device;
int dma_map_sgtable(struct device *dev, struct sg_table *table, enum dma_data_direction direction,
		    unsigned long attributes);
/* Addresses for a device never change, and both machines keep their caches coherent. */
#define dma_unmap_sgtable(dev, table, direction, attributes) \
	((void)(dev), (void)(table), (void)(direction), (void)(attributes))
#define dma_sync_sgtable_for_device(dev, table, direction) ((void)(dev), (void)(table), (void)(direction), wmb())
#define dma_sync_sgtable_for_cpu(dev, table, direction) ((void)(dev), (void)(table), (void)(direction), rmb())
#define DMA_ATTR_WEAK_ORDERING BIT(1)
#define DMA_ATTR_NO_WARN BIT(8)
#define dma_max_mapping_size(dev) ((void)(dev), (size_t)~0ul)
dma_addr_t dma_map_resource(struct device *dev, phys_addr_t address, size_t size, enum dma_data_direction direction,
			    unsigned long attributes);
#define dma_unmap_resource(dev, address, size, direction, attributes) \
	((void)(dev), (void)(address), (void)(size), (void)(direction), (void)(attributes))

/* A mapping that a program asks for. The answer goes to the supervisor, which makes it. */
struct vm_area_struct;
struct vm_fault {
	struct vm_area_struct *vma;
	unsigned long address;
	pgoff_t pgoff;
	unsigned int flags;
	struct page *page;
};
struct vm_operations_struct {
	void (*open)(struct vm_area_struct *area);
	void (*close)(struct vm_area_struct *area);
	vm_fault_t (*fault)(struct vm_fault *fault);
	vm_fault_t (*huge_fault)(struct vm_fault *fault, unsigned int order);
	vm_fault_t (*page_mkwrite)(struct vm_fault *fault);
	vm_fault_t (*pfn_mkwrite)(struct vm_fault *fault);
	int (*access)(struct vm_area_struct *area, unsigned long address, void *data, int size, int write);
};
struct mm_struct;
struct vm_area_struct {
	unsigned long vm_start, vm_end, vm_pgoff;
	vm_flags_t vm_flags;
	pgprot_t vm_page_prot;
	const struct vm_operations_struct *vm_ops;
	void *vm_private_data;
	struct file *vm_file;
	struct mm_struct *vm_mm;
	/* What the driver put there: so many pages from this one on. */
	unsigned long ll_frame, ll_count;
};
#define VM_READ 1ul
#define VM_WRITE 2ul
#define VM_EXEC 4ul
#define VM_SHARED 8ul
#define VM_MAYREAD 0x10ul
#define VM_MAYWRITE 0x20ul
#define VM_MAYEXEC 0x40ul
#define VM_PFNMAP 0x400ul
#define VM_IO 0x4000ul
#define VM_DONTCOPY 0x20000ul
#define VM_DONTEXPAND 0x40000ul
#define VM_DONTDUMP 0x4000000ul
#define VM_MIXEDMAP 0x10000000ul
#define VM_FAULT_OOM 1u
#define VM_FAULT_SIGBUS 2u
#define VM_FAULT_NOPAGE 0x100u
#define vm_flags_set(area, flags) ((void)((area)->vm_flags |= (flags)))
#define vm_flags_clear(area, flags) ((void)((area)->vm_flags &= ~(flags)))
#define vm_flags_mod(area, set, clear) ((void)((area)->vm_flags = ((area)->vm_flags & ~(clear)) | (set)))
#define vma_pages(area) (((area)->vm_end - (area)->vm_start) >> PAGE_SHIFT)
#define is_cow_mapping(flags) (((flags) & (VM_SHARED | VM_MAYWRITE)) == VM_MAYWRITE)
#define vm_get_page_prot(flags) ((void)(flags), PAGE_KERNEL)
int io_remap_pfn_range(struct vm_area_struct *area, unsigned long address, unsigned long frame, unsigned long size,
		       pgprot_t protection);
#define remap_pfn_range(area, address, frame, size, protection) \
	io_remap_pfn_range(area, address, frame, size, protection)
vm_fault_t vmf_insert_pfn(struct vm_area_struct *area, unsigned long address, unsigned long frame);
void vma_set_file(struct vm_area_struct *area, struct file *file);

/* Memory of the domain, or registers behind it. */
struct iosys_map {
	union {
		void __iomem *vaddr_iomem;
		void *vaddr;
	};
	bool is_iomem;
};
#define IOSYS_MAP_INIT_VADDR(address) { .vaddr = (address), .is_iomem = false }
#define IOSYS_MAP_INIT_VADDR_IOMEM(address) { .vaddr_iomem = (address), .is_iomem = true }
#define IOSYS_MAP_INIT_OFFSET(map, offset) ({ struct iosys_map at_ = *(map); iosys_map_incr(&at_, offset); at_; })
static inline void iosys_map_set_vaddr(struct iosys_map *map, void *address)
{
	*map = (struct iosys_map){ .vaddr = address };
}
static inline void iosys_map_set_vaddr_iomem(struct iosys_map *map, void __iomem *address)
{
	*map = (struct iosys_map){ .vaddr_iomem = address, .is_iomem = true };
}
#define iosys_map_is_null(map) (!(map)->vaddr)
#define iosys_map_is_set(map) (!iosys_map_is_null(map))
static inline bool iosys_map_is_equal(const struct iosys_map *a, const struct iosys_map *b)
{
	return a->vaddr == b->vaddr && a->is_iomem == b->is_iomem;
}
static inline void iosys_map_clear(struct iosys_map *map)
{
	*map = (struct iosys_map){ .vaddr = NULL };
}
static inline void iosys_map_incr(struct iosys_map *map, size_t bytes)
{
	map->vaddr = (char *)map->vaddr + bytes;
}
/* Whole words, because registers take no single bytes everywhere. */
void ll_copy_to_io(volatile void __iomem *to, const void *from, size_t size);
void ll_copy_from_io(void *to, const volatile void __iomem *from, size_t size);
void ll_set_io(volatile void __iomem *to, int byte, size_t size);
#define memcpy_toio(to, from, size) ll_copy_to_io(to, from, size)
#define memcpy_fromio(to, from, size) ll_copy_from_io(to, from, size)
#define memset_io(to, byte, size) ll_set_io(to, byte, size)
static inline void iosys_map_memcpy_to(struct iosys_map *map, size_t offset, const void *from, size_t size)
{
	if (map->is_iomem)
		memcpy_toio((char *)map->vaddr_iomem + offset, from, size);
	else
		memcpy((char *)map->vaddr + offset, from, size);
}
static inline void iosys_map_memcpy_from(void *to, const struct iosys_map *map, size_t offset, size_t size)
{
	if (map->is_iomem)
		memcpy_fromio(to, (const char *)map->vaddr_iomem + offset, size);
	else
		memcpy(to, (const char *)map->vaddr + offset, size);
}
static inline void iosys_map_memset(struct iosys_map *map, size_t offset, int byte, size_t size)
{
	if (map->is_iomem)
		memset_io((char *)map->vaddr_iomem + offset, byte, size);
	else
		memset((char *)map->vaddr + offset, byte, size);
}

#endif
