/* SPDX-License-Identifier: MIT */
/* Lists through members of their elements. */
#ifndef LL_LIST_H
#define LL_LIST_H

#include "base.h"

struct list_head {
	struct list_head *next, *prev;
};

#define LIST_HEAD_INIT(name) { &(name), &(name) }
#define LIST_HEAD(name) struct list_head name = LIST_HEAD_INIT(name)
static inline void INIT_LIST_HEAD(struct list_head *list)
{
	list->next = list->prev = list;
}
static inline bool list_empty(const struct list_head *list)
{
	return list->next == list;
}
static inline void ll_list_join(struct list_head *left, struct list_head *right)
{
	left->next = right;
	right->prev = left;
}
static inline void list_add(struct list_head *entry, struct list_head *list)
{
	ll_list_join(entry, list->next);
	ll_list_join(list, entry);
}
static inline void list_add_tail(struct list_head *entry, struct list_head *list)
{
	list_add(entry, list->prev);
}
static inline void list_del_init(struct list_head *entry)
{
	ll_list_join(entry->prev, entry->next);
	INIT_LIST_HEAD(entry);
}
static inline void list_del(struct list_head *entry)
{
	ll_list_join(entry->prev, entry->next);
	/* Not in a list and not an empty one. Using it is a fault. */
	entry->next = entry->prev = NULL;
}
#define __list_del_entry(entry) ll_list_join((entry)->prev, (entry)->next)
static inline void list_replace(struct list_head *old, struct list_head *entry)
{
	ll_list_join(entry, old->next);
	ll_list_join(old->prev, entry);
}
static inline void list_move(struct list_head *entry, struct list_head *list)
{
	ll_list_join(entry->prev, entry->next);
	list_add(entry, list);
}
static inline void list_move_tail(struct list_head *entry, struct list_head *list)
{
	ll_list_join(entry->prev, entry->next);
	list_add_tail(entry, list);
}
/* Puts all elements of one list behind an element of another. The first keeps its old pointers. */
static inline void list_splice(const struct list_head *from, struct list_head *after)
{
	if (list_empty(from))
		return;
	ll_list_join(from->prev, after->next);
	ll_list_join(after, from->next);
}
static inline void list_splice_tail(const struct list_head *from, struct list_head *list)
{
	list_splice(from, list->prev);
}
static inline void list_splice_init(struct list_head *from, struct list_head *after)
{
	list_splice(from, after);
	INIT_LIST_HEAD(from);
}
static inline void list_splice_tail_init(struct list_head *from, struct list_head *list)
{
	list_splice_tail(from, list);
	INIT_LIST_HEAD(from);
}
static inline bool list_is_first(const struct list_head *entry, const struct list_head *list)
{
	return entry->prev == list;
}
static inline bool list_is_last(const struct list_head *entry, const struct list_head *list)
{
	return entry->next == list;
}
static inline bool list_is_singular(const struct list_head *list)
{
	return !list_empty(list) && list->next == list->prev;
}
typedef int (*list_cmp_func_t)(void *data, const struct list_head *a, const struct list_head *b);
/* Equal elements keep their order. */
void list_sort(void *data, struct list_head *list, list_cmp_func_t compare);

#define list_entry(pointer, type, member) container_of(pointer, type, member)
#define list_first_entry(list, type, member) list_entry((list)->next, type, member)
#define list_last_entry(list, type, member) list_entry((list)->prev, type, member)
#define list_first_entry_or_null(list, type, member) \
	(list_empty(list) ? NULL : list_first_entry(list, type, member))
#define list_last_entry_or_null(list, type, member) (list_empty(list) ? NULL : list_last_entry(list, type, member))
#define ll_list_next(at, member) list_entry((at)->member.next, __typeof__(*(at)), member)
#define ll_list_prev(at, member) list_entry((at)->member.prev, __typeof__(*(at)), member)
#define list_next_entry(at, member) ll_list_next(at, member)
#define list_prev_entry(at, member) ll_list_prev(at, member)
#define list_entry_is_head(at, list, member) (&(at)->member == (list))

#define list_for_each(at, list) for ((at) = (list)->next; (at) != (list); (at) = (at)->next)
#define list_for_each_safe(at, following, list) \
	for ((at) = (list)->next, (following) = (at)->next; (at) != (list); \
	     (at) = (following), (following) = (at)->next)
#define list_for_each_entry(at, list, member) \
	for ((at) = list_first_entry(list, __typeof__(*(at)), member); !list_entry_is_head(at, list, member); \
	     (at) = ll_list_next(at, member))
#define list_for_each_entry_reverse(at, list, member) \
	for ((at) = list_last_entry(list, __typeof__(*(at)), member); !list_entry_is_head(at, list, member); \
	     (at) = ll_list_prev(at, member))
#define list_for_each_entry_from(at, list, member) \
	for (; !list_entry_is_head(at, list, member); (at) = ll_list_next(at, member))
#define list_for_each_entry_from_reverse(at, list, member) \
	for (; !list_entry_is_head(at, list, member); (at) = ll_list_prev(at, member))
#define list_for_each_entry_continue(at, list, member) \
	for ((at) = ll_list_next(at, member); !list_entry_is_head(at, list, member); (at) = ll_list_next(at, member))
#define list_for_each_entry_continue_reverse(at, list, member) \
	for ((at) = ll_list_prev(at, member); !list_entry_is_head(at, list, member); (at) = ll_list_prev(at, member))
/* The body may take the element out. */
#define list_for_each_entry_safe(at, following, list, member) \
	for ((at) = list_first_entry(list, __typeof__(*(at)), member), (following) = ll_list_next(at, member); \
	     !list_entry_is_head(at, list, member); (at) = (following), (following) = ll_list_next(following, member))
#define list_for_each_entry_safe_reverse(at, following, list, member) \
	for ((at) = list_last_entry(list, __typeof__(*(at)), member), (following) = ll_list_prev(at, member); \
	     !list_entry_is_head(at, list, member); (at) = (following), (following) = ll_list_prev(following, member))

/* Readers cannot be stopped in the middle, so the variants for them are the ordinary ones. */
#define list_add_rcu(entry, list) list_add(entry, list)
#define list_add_tail_rcu(entry, list) list_add_tail(entry, list)
#define list_del_rcu(entry) list_del(entry)
#define list_for_each_entry_rcu(at, list, member, ...) list_for_each_entry(at, list, member)

struct hlist_node {
	struct hlist_node *next, **pprev;
};
struct hlist_head {
	struct hlist_node *first;
};
#define hlist_entry_safe(pointer, type, member) \
	({ __auto_type node_ = (pointer); node_ ? container_of(node_, type, member) : NULL; })

static inline void INIT_HLIST_NODE(struct hlist_node *node)
{
	*node = (struct hlist_node){ 0 };
}
static inline void ll_hlist_insert(struct hlist_node *node, struct hlist_node **link)
{
	node->pprev = link;
	node->next = *link;
	if (node->next)
		node->next->pprev = &node->next;
	*link = node;
}
#define hlist_add_head(node, head) ll_hlist_insert(node, &(head)->first)
#define hlist_add_behind(node, after) ll_hlist_insert(node, &(after)->next)
static inline void hlist_del(struct hlist_node *node)
{
	*node->pprev = node->next;
	if (node->next)
		node->next->pprev = node->pprev;
	INIT_HLIST_NODE(node);
}
#define ll_hlist_item(node, at, member) hlist_entry_safe(node, __typeof__(*(at)), member)
#define hlist_for_each_entry(at, head, member) \
	for ((at) = ll_hlist_item((head)->first, at, member); at; (at) = ll_hlist_item((at)->member.next, at, member))
#define hlist_for_each_entry_safe(at, tmp, head, member) \
	for ((at) = ll_hlist_item((head)->first, at, member); (at) && ((tmp) = (at)->member.next, true); \
	     (at) = ll_hlist_item(tmp, at, member))

/* A stack whose elements are all taken at once. */
struct llist_node {
	struct llist_node *next;
};
struct llist_head {
	struct llist_node *first;
};
static inline void init_llist_head(struct llist_head *list)
{
	list->first = NULL;
}
static inline bool llist_empty(const struct llist_head *list)
{
	return !list->first;
}
/* True when the list was empty. */
static inline bool llist_add(struct llist_node *entry, struct llist_head *list)
{
	entry->next = list->first;
	list->first = entry;
	return !entry->next;
}
static inline struct llist_node *llist_del_all(struct llist_head *list)
{
	struct llist_node *const all = list->first;

	list->first = NULL;
	return all;
}
#define ll_llist_entry(node, at, member) hlist_entry_safe(node, __typeof__(*(at)), member)
#define llist_for_each_entry_safe(at, following, node, member) \
	for ((at) = ll_llist_entry(node, at, member); \
	     (at) && ((following) = ll_llist_entry((at)->member.next, at, member), true); (at) = (following))

#endif
