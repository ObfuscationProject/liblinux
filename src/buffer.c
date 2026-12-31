/* SPDX-License-Identifier: MIT */
/* Sets of pages for buffers, lists of them for a device, and mappings into programs. */
#include <ll/buffer.h>
#include <ll/file.h>
#include <ll/misc.h>
#include <ll/pci.h>

static LIST_HEAD(buffers);

struct ll_buffer *ll_buffer_alloc(unsigned long pages)
{
	struct ll_buffer *buffer;

	if (!pages || pages > 1ul << LL_FRAME_PAGES)
		return NULL;
	buffer = kzalloc(struct_size(buffer, bus, pages), GFP_KERNEL);
	if (!buffer)
		return NULL;
	buffer->count = pages;
	buffer->pages = kcalloc(pages, sizeof(struct page), GFP_KERNEL);
	if (!buffer->pages || ll_pages_get(buffer)) {
		kfree(buffer->pages);
		kfree(buffer);
		return NULL;
	}
	for (unsigned long i = 0; i < pages; ++i) {
		buffer->pages[i].head = &buffer->pages[i];
		buffer->pages[i].private = (unsigned long)buffer;
		refcount_set(&buffer->pages[i].count, 1);
	}
	list_add(&buffer->entry, &buffers);
	return buffer;
}

void ll_buffer_free(struct ll_buffer *buffer)
{
	if (!buffer)
		return;
	BUG_ON(buffer->views);
	list_del(&buffer->entry);
	ll_pages_put(buffer);
	kfree(buffer->pages);
	kfree(buffer);
}

static struct ll_buffer *buffer_of(const struct page *page)
{
	return ll_page_in_heap(page) ? NULL : (struct ll_buffer *)page->private;
}

phys_addr_t ll_page_bus(const struct page *page)
{
	const struct ll_buffer *const buffer = buffer_of(page);

	return buffer ? buffer->bus[page - buffer->pages] :
			dma_map_single(NULL, page_address(page), PAGE_SIZE, DMA_BIDIRECTIONAL);
}

unsigned long ll_page_frame(const struct page *page)
{
	const struct ll_buffer *const buffer = buffer_of(page);

	return buffer ? LL_FRAME_SET | (unsigned long)buffer->id << LL_FRAME_PAGES | (unsigned long)(page - buffer->pages) :
			(unsigned long)(ll_page_bus(page) >> PAGE_SHIFT);
}

void *ll_page_view(struct page *page)
{
	const struct ll_buffer *const buffer = buffer_of(page);

	if (!buffer)
		return page_address(page);
	return buffer->views ? (char *)buffer->view + (page - buffer->pages) * PAGE_SIZE : NULL;
}

struct file *shmem_file_setup(const char *name, loff_t size, unsigned long flags)
{
	static const struct file_operations none = { .owner = NULL };
	struct inode *const inode = alloc_anon_inode(NULL);
	struct file *file;

	(void)flags;
	if (IS_ERR(inode))
		return ERR_CAST(inode);
	inode->i_size = size;
	inode->i_data.pages = (unsigned long)(PAGE_ALIGN((u64)size) >> PAGE_SHIFT);
	file = alloc_file_pseudo(inode, NULL, name, O_RDWR, &none);
	if (IS_ERR(file))
		iput(inode);
	return file;
}

struct file *shmem_file_setup_with_mnt(struct vfsmount *mount, const char *name, loff_t size, unsigned long flags)
{
	(void)mount;
	return shmem_file_setup(name, size, flags);
}

struct folio *shmem_read_folio_gfp(struct address_space *space, pgoff_t index, gfp_t flags)
{
	(void)flags;
	if (index >= space->pages)
		return ERR_PTR(-EINVAL);
	if (!space->buffer)
		space->buffer = ll_buffer_alloc(space->pages);
	return space->buffer ? page_folio(&space->buffer->pages[index]) : ERR_PTR(-ENOMEM);
}

/* Only as a whole: a buffer whose contents are no longer wanted. */
void ll_shmem_truncate(struct address_space *space, loff_t from, loff_t to)
{
	if (from || (to != -1 && (u64)to + 1 < (u64)space->pages << PAGE_SHIFT))
		return;
	ll_buffer_free(space->buffer);
	space->buffer = NULL;
}

void *vmap(struct page **pages, unsigned int count, unsigned long flags, pgprot_t protection)
{
	struct ll_buffer *const buffer = count ? buffer_of(pages[0]) : NULL;

	(void)flags;
	if (!buffer || buffer->count != count)
		return NULL;
	for (unsigned int i = 0; i < count; ++i)
		if (pages[i] != &buffer->pages[i])
			return NULL;
	if (!buffer->views) {
		buffer->view = ll_pages_map(buffer, protection.type);
		buffer->view_type = protection.type;
		if (!buffer->view)
			return NULL;
	}
	++buffer->views;
	return buffer->view;
}

void vunmap(const void *address)
{
	struct ll_buffer *buffer;

	if (!address)
		return;
	list_for_each_entry(buffer, &buffers, entry) {
		if (!buffer->views || buffer->view != address)
			continue;
		if (!--buffer->views) {
			ll_pages_unmap(buffer);
			buffer->view = NULL;
		}
		return;
	}
	ll_panic("vunmap of unknown memory");
}

int sg_alloc_table(struct sg_table *table, unsigned int count, gfp_t flags)
{
	*table = (struct sg_table){ NULL };
	if (!count)
		return -EINVAL;
	table->sgl = kcalloc(count, sizeof(struct scatterlist), flags);
	if (!table->sgl)
		return -ENOMEM;
	sg_init_table(table->sgl, count);
	table->nents = table->orig_nents = count;
	return 0;
}

void sg_free_table(struct sg_table *table)
{
	kfree(table->sgl);
	*table = (struct sg_table){ NULL };
}

/* One entry for each run of pages that is in one piece for the device. */
int sg_alloc_table_from_pages_segment(struct sg_table *table, struct page **pages, unsigned int count,
				      unsigned int offset, unsigned long size, unsigned int longest, gfp_t flags)
{
	const unsigned int most = longest & ~(unsigned int)(PAGE_SIZE - 1);
	unsigned int entries = 0;
	struct scatterlist *entry;
	int error;

	if (!most || !count || offset >= PAGE_SIZE || size > ((unsigned long)count << PAGE_SHIFT) - offset)
		return -EINVAL;
	for (int fill = 0; fill < 2; ++fill) {
		unsigned long left = size;

		entry = fill ? table->sgl : NULL;
		for (unsigned int first = 0, next; first < count; first = next) {
			const unsigned int skip = first ? 0 : offset;
			unsigned long bytes;

			next = first + 1;
			while (next < count && (unsigned long)(next - first + 1) << PAGE_SHIFT <= most &&
			       ll_page_bus(pages[next]) == ll_page_bus(pages[next - 1]) + PAGE_SIZE &&
			       pages[next] == pages[next - 1] + 1)
				++next;
			bytes = min(left, ((unsigned long)(next - first) << PAGE_SHIFT) - skip);
			left -= bytes;
			if (fill) {
				sg_set_page(entry, pages[first], (unsigned int)bytes, skip);
				entry = sg_next(entry);
			} else {
				++entries;
			}
		}
		if (fill)
			break;
		error = sg_alloc_table(table, entries, flags);
		if (error)
			return error;
	}
	return 0;
}

int sg_nents_for_len(struct scatterlist *list, u64 size)
{
	int count = 0;

	for (; list && size; list = sg_next(list), ++count) {
		if (list->length >= size)
			return count + 1;
		size -= list->length;
	}
	return size ? -EINVAL : count;
}

bool ll_sg_next_page(struct sg_page_iter *at, struct scatterlist *list)
{
	if (!at->started) {
		at->started = true;
		at->sg = list;
	} else {
		++at->sg_pgoffset;
	}
	while (at->sg && at->sg_pgoffset >= PAGE_ALIGN((u64)at->sg->offset + at->sg->length) >> PAGE_SHIFT) {
		at->sg = sg_next(at->sg);
		at->sg_pgoffset = 0;
	}
	return at->sg != NULL;
}

int dma_map_sgtable(struct device *dev, struct sg_table *table, enum dma_data_direction direction,
		    unsigned long attributes)
{
	struct scatterlist *entry;
	unsigned int i;

	(void)dev, (void)direction, (void)attributes;
	for_each_sgtable_sg(table, entry, i) {
		const dma_addr_t address = ll_page_bus(entry->page);

		if (address == DMA_MAPPING_ERROR)
			return -EIO;
		entry->dma_address = address + entry->offset;
	}
	table->nents = table->orig_nents;
	dma_wmb();
	return 0;
}

dma_addr_t dma_map_resource(struct device *dev, phys_addr_t address, size_t size, enum dma_data_direction direction,
			    unsigned long attributes)
{
	(void)dev, (void)size, (void)direction, (void)attributes;
	return address;
}

int io_remap_pfn_range(struct vm_area_struct *area, unsigned long address, unsigned long frame, unsigned long size,
		       pgprot_t protection)
{
	if (address != area->vm_start || size != area->vm_end - area->vm_start || area->ll_count)
		return -EINVAL;
	area->ll_frame = frame;
	area->ll_count = size >> PAGE_SHIFT;
	area->vm_page_prot = protection;
	return 0;
}

/* A mapping is one run. The pages come in their order. */
vm_fault_t vmf_insert_pfn(struct vm_area_struct *area, unsigned long address, unsigned long frame)
{
	const unsigned long index = (address - area->vm_start) >> PAGE_SHIFT;

	if (!index && !area->ll_count)
		area->ll_frame = frame;
	if (index != area->ll_count || frame != area->ll_frame + index)
		return VM_FAULT_SIGBUS;
	++area->ll_count;
	return VM_FAULT_NOPAGE;
}

void vma_set_file(struct vm_area_struct *area, struct file *file)
{
	struct file *const before = area->vm_file;

	area->vm_file = get_file(file);
	if (before)
		fput(before);
}

void ll_copy_to_io(volatile void __iomem *to, const void *from, size_t size)
{
	volatile u8 *out = to;
	const u8 *in = from;

	for (; size && (uintptr_t)out % 4; --size)
		*out++ = *in++;
	for (; size >= 4; out += 4, in += 4, size -= 4) {
		u32 word;

		memcpy(&word, in, 4);
		*(volatile u32 *)out = word;
	}
	while (size--)
		*out++ = *in++;
}

void ll_copy_from_io(void *to, const volatile void __iomem *from, size_t size)
{
	const volatile u8 *in = from;
	u8 *out = to;

	for (; size && (uintptr_t)in % 4; --size)
		*out++ = *in++;
	for (; size >= 4; out += 4, in += 4, size -= 4) {
		const u32 word = *(const volatile u32 *)in;

		memcpy(out, &word, 4);
	}
	while (size--)
		*out++ = *in++;
}

void ll_set_io(volatile void __iomem *to, int byte, size_t size)
{
	volatile u8 *out = to;

	while (size--)
		*out++ = (u8)byte;
}
