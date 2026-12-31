/* SPDX-License-Identifier: MIT */
/* Packet buffers. */
#include "runtime.h"

static struct sk_buff *wrap(void *data, unsigned int size, bool frag)
{
	struct sk_buff *skb = kzalloc(sizeof(*skb), GFP_ATOMIC);

	if (!skb)
		return NULL;
	skb->head = skb->data = data;
	skb->end = (unsigned int)SKB_WITH_OVERHEAD(size);
	skb->truesize = size + sizeof(*skb);
	skb->head_frag = frag;
	refcount_set(&skb->users, 1);
	memset(skb_shinfo(skb), 0, sizeof(struct skb_shared_info));
	return skb;
}

struct sk_buff *alloc_skb(unsigned int size, gfp_t flags)
{
	const unsigned int total = SKB_DATA_ALIGN(size) + SKB_DATA_ALIGN(sizeof(struct skb_shared_info));
	void *data = kmalloc(total, flags);
	struct sk_buff *skb;

	if (!data)
		return NULL;
	skb = wrap(data, total, false);
	if (!skb)
		kfree(data);
	return skb;
}

struct sk_buff *build_skb(void *data, unsigned int size)
{
	BUG_ON(size < SKB_DATA_ALIGN(sizeof(struct skb_shared_info)));
	return wrap(data, size, true);
}

struct sk_buff *napi_alloc_skb(struct napi_struct *napi, unsigned int size)
{
	return ll_netdev_alloc_skb(napi->dev, size, GFP_ATOMIC);
}

struct sk_buff *ll_netdev_alloc_skb(struct net_device *dev, unsigned int size, gfp_t flags)
{
	struct sk_buff *skb = alloc_skb(size + NET_SKB_PAD + NET_IP_ALIGN, flags);

	if (skb) {
		skb_reserve(skb, NET_SKB_PAD + NET_IP_ALIGN);
		skb->dev = dev;
	}
	return skb;
}

void kfree_skb(struct sk_buff *skb)
{
	if (!skb || !refcount_dec_and_test(&skb->users))
		return;
	ll_net_finished += skb->native;
	for (unsigned int i = 0; i < skb_shinfo(skb)->nr_frags; ++i)
		put_page(skb_frag_page(&skb_shinfo(skb)->frags[i]));
	BUG_ON(skb_shinfo(skb)->frag_list);
	if (skb->head_frag)
		put_page(virt_to_head_page(skb->head));
	else
		kfree(skb->head);
	kfree(skb);
}

void skb_reserve(struct sk_buff *skb, int size)
{
	BUG_ON(size < 0 || skb->len || skb->tail + (unsigned int)size > skb->end);
	skb->data += size;
	skb->tail += (unsigned int)size;
}

void *__skb_put(struct sk_buff *skb, unsigned int size)
{
	void *start = skb_tail_pointer(skb);

	BUG_ON(skb->data_len || size > skb->end - skb->tail);
	skb->tail += size;
	skb->len += size;
	return start;
}

void *skb_put(struct sk_buff *skb, unsigned int size)
{
	return __skb_put(skb, size);
}

void *skb_put_data(struct sk_buff *skb, const void *data, unsigned int size)
{
	return memcpy(__skb_put(skb, size), data, size);
}

void *__skb_push(struct sk_buff *skb, unsigned int size)
{
	BUG_ON(size > skb_headroom(skb));
	skb->data -= size;
	skb->len += size;
	return skb->data;
}

void *__skb_pull(struct sk_buff *skb, unsigned int size)
{
	BUG_ON(size > skb_headlen(skb));
	skb->data += size;
	skb->len -= size;
	return skb->data;
}

void skb_trim(struct sk_buff *skb, unsigned int length)
{
	if (length >= skb->len)
		return;
	BUG_ON(skb->data_len);
	skb->len = length;
	skb->tail = skb_headroom(skb) + length;
}

int pskb_trim(struct sk_buff *skb, unsigned int length)
{
	struct skb_shared_info *shared = skb_shinfo(skb);

	while (skb->data_len && length < skb->len) {
		skb_frag_t *last = &shared->frags[shared->nr_frags - 1];
		const unsigned int cut = min(skb->len - length, last->len);

		last->len -= cut;
		skb->len -= cut;
		skb->data_len -= cut;
		if (!last->len) {
			put_page(last->page);
			--shared->nr_frags;
		}
	}
	skb_trim(skb, length);
	return 0;
}

/* Frees the buffer when the zeros do not fit, as the driver expects. */
int skb_put_padto(struct sk_buff *skb, unsigned int length)
{
	unsigned int more;

	if (skb->len >= length)
		return 0;
	more = length - skb->len;
	if (skb_tailroom(skb) < (int)more) {
		kfree_skb(skb);
		return -ENOMEM;
	}
	memset(__skb_put(skb, more), 0, more);
	return 0;
}

void *__pskb_pull_tail(struct sk_buff *skb, int more)
{
	struct skb_shared_info *shared = skb_shinfo(skb);
	unsigned int gone = 0, left = (unsigned int)more;

	if (more < 0 || left > skb->data_len || left > skb->end - skb->tail ||
	    skb_copy_bits(skb, (int)skb_headlen(skb), skb_tail_pointer(skb), more))
		return NULL;
	skb->tail += left;
	skb->data_len -= left;
	while (left) {
		skb_frag_t *frag = &shared->frags[gone];
		const unsigned int part = min(left, frag->len);

		frag->offset += part;
		frag->len -= part;
		left -= part;
		if (frag->len)
			break;
		put_page(frag->page);
		++gone;
	}
	shared->nr_frags -= (u8)gone;
	memmove(shared->frags, shared->frags + gone, shared->nr_frags * sizeof(shared->frags[0]));
	return skb_tail_pointer(skb);
}

void skb_add_rx_frag(struct sk_buff *skb, int index, struct page *page, int offset, int size, unsigned int truesize)
{
	struct skb_shared_info *shared = skb_shinfo(skb);

	BUG_ON(index != shared->nr_frags || index >= MAX_SKB_FRAGS);
	skb_frag_fill_page_desc(&shared->frags[index], page, offset, size);
	++shared->nr_frags;
	skb->len += (unsigned int)size;
	skb->data_len += (unsigned int)size;
	skb->truesize += truesize;
}

void skb_coalesce_rx_frag(struct sk_buff *skb, int index, int size, unsigned int truesize)
{
	skb_shinfo(skb)->frags[index].len += (u32)size;
	skb->len += (unsigned int)size;
	skb->data_len += (unsigned int)size;
	skb->truesize += truesize;
}

bool skb_can_coalesce(struct sk_buff *skb, int index, const struct page *page, int offset)
{
	const skb_frag_t *last;

	if (!index)
		return false;
	last = &skb_shinfo(skb)->frags[index - 1];
	return page == last->page && (u32)offset == last->offset + last->len;
}

int skb_copy_bits(const struct sk_buff *skb, int offset, void *to, int size)
{
	const unsigned int linear = skb_headlen(skb);
	unsigned int at = (unsigned int)offset, left = (unsigned int)size, start = linear;
	char *out = to;

	if (offset < 0 || size < 0 || at > skb->len || left > skb->len - at)
		return -EFAULT;
	if (at < linear) {
		const unsigned int part = min(left, linear - at);

		memcpy(out, skb->data + at, part);
		out += part, at += part, left -= part;
	}
	for (unsigned int i = 0; left; ++i) {
		const skb_frag_t *frag = &skb_shinfo(skb)->frags[i];

		if (at < start + frag->len) {
			const unsigned int part = min(left, start + frag->len - at);

			memcpy(out, skb_frag_address(frag) + (at - start), part);
			out += part, at += part, left -= part;
		}
		start += frag->len;
	}
	return 0;
}

int skb_to_sgvec(struct sk_buff *skb, struct scatterlist *list, int offset, int size)
{
	const unsigned int linear = skb_headlen(skb);
	unsigned int at = (unsigned int)offset, left = (unsigned int)size, start = linear;
	int count = 0;

	BUG_ON(at > skb->len || left > skb->len - at || !left);
	if (at < linear) {
		const unsigned int part = min(left, linear - at);

		sg_set_buf(&list[count++], skb->data + at, part);
		at += part, left -= part;
	}
	for (unsigned int i = 0; left; ++i) {
		const skb_frag_t *frag = &skb_shinfo(skb)->frags[i];

		if (at < start + frag->len) {
			const unsigned int part = min(left, start + frag->len - at);

			sg_set_page(&list[count++], frag->page, part, frag->offset + (at - start));
			at += part, left -= part;
		}
		start += frag->len;
	}
	list[count - 1].last = true;
	return count;
}

__be16 eth_type_trans(struct sk_buff *skb, struct net_device *dev)
{
	const struct ethhdr *header = (const struct ethhdr *)skb->data;

	skb->dev = dev;
	skb_reset_mac_header(skb);
	__skb_pull(skb, ETH_HLEN);
	if (header->h_dest[0] & 1) {
		static const u8 broadcast[ETH_ALEN] = { 255, 255, 255, 255, 255, 255 };

		skb->pkt_type = memcmp(header->h_dest, broadcast, ETH_ALEN) ? PACKET_MULTICAST : PACKET_BROADCAST;
	} else {
		skb->pkt_type = memcmp(header->h_dest, dev->dev_addr, ETH_ALEN) ? PACKET_OTHERHOST : PACKET_HOST;
	}
	return ntohs(header->h_proto) >= 0x600 ? header->h_proto : htons(ETH_P_802_2);
}
