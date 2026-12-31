/* SPDX-License-Identifier: MIT */
/*
 * Red-black trees through members of their elements, also with a value per node that sums up
 * the nodes below it, and trees of intervals made of them.
 */
#ifndef LL_TREE_H
#define LL_TREE_H

#include "base.h"

struct rb_node {
	/* The address of the parent, and 1 for a black node. */
	unsigned long parent;
	struct rb_node *rb_left, *rb_right;
} __aligned(sizeof(long));
struct rb_root {
	struct rb_node *rb_node;
};
/* It also knows the first node. */
struct rb_root_cached {
	struct rb_root rb_root;
	struct rb_node *rb_leftmost;
};
struct rb_augment_callbacks {
	/* Sets the values from a node up to, and without, stop. */
	void (*propagate)(struct rb_node *node, struct rb_node *stop);
	/* The second node takes the place and the value of the first. */
	void (*copy)(struct rb_node *old, struct rb_node *node);
	/* A rotation moved the second node to where the first was. */
	void (*rotate)(struct rb_node *old, struct rb_node *node);
};

#define RB_ROOT ((struct rb_root){ NULL })
#define RB_ROOT_CACHED ((struct rb_root_cached){ { NULL }, NULL })
#define RB_EMPTY_ROOT(root) (!(root)->rb_node)
#define rb_parent(node) ((struct rb_node *)((node)->parent & ~3ul))
/* A node that is in no tree is its own parent. */
#define RB_CLEAR_NODE(node) ((void)((node)->parent = (unsigned long)(node)))
#define RB_EMPTY_NODE(node) ((node)->parent == (unsigned long)(node))
#define rb_entry(node, type, member) container_of(node, type, member)
#define rb_entry_safe(node, type, member) \
	({ __auto_type node_ = (node); node_ ? container_of(node_, type, member) : NULL; })

/* Puts a new leaf where a search ended. One of the insertions below must follow. */
static inline void rb_link_node(struct rb_node *node, struct rb_node *parent, struct rb_node **link)
{
	node->parent = (unsigned long)parent;
	node->rb_left = node->rb_right = NULL;
	*link = node;
}
void rb_insert_augmented(struct rb_node *node, struct rb_root *root, const struct rb_augment_callbacks *augment);
void rb_erase_augmented(struct rb_node *node, struct rb_root *root, const struct rb_augment_callbacks *augment);
struct rb_node *rb_first(const struct rb_root *root);
struct rb_node *rb_last(const struct rb_root *root);
struct rb_node *rb_next(const struct rb_node *node);
struct rb_node *rb_prev(const struct rb_node *node);

#define rb_insert_color(node, root) rb_insert_augmented(node, root, NULL)
#define rb_erase(node, root) rb_erase_augmented(node, root, NULL)
#define rb_first_cached(root) ((root)->rb_leftmost)
static inline void rb_insert_augmented_cached(struct rb_node *node, struct rb_root_cached *root, bool leftmost,
					      const struct rb_augment_callbacks *augment)
{
	if (leftmost)
		root->rb_leftmost = node;
	rb_insert_augmented(node, &root->rb_root, augment);
}
static inline void rb_erase_augmented_cached(struct rb_node *node, struct rb_root_cached *root,
					     const struct rb_augment_callbacks *augment)
{
	if (root->rb_leftmost == node)
		root->rb_leftmost = rb_next(node);
	rb_erase_augmented(node, &root->rb_root, augment);
}
#define rb_insert_color_cached(node, root, leftmost) rb_insert_augmented_cached(node, root, leftmost, NULL)
#define rb_erase_cached(node, root) rb_erase_augmented_cached(node, root, NULL)

/* The callbacks for a value that is the largest one among a node and all below it. */
#define RB_DECLARE_CALLBACKS_MAX(scope, name, type, field, value_type, value, own) \
	static void name##_propagate(struct rb_node *node, struct rb_node *stop) \
	{ \
		for (; node != stop; node = rb_parent(node)) { \
			type *const at = rb_entry(node, type, field); \
			value_type most = own(at); \
			if (node->rb_left && rb_entry(node->rb_left, type, field)->value > most) \
				most = rb_entry(node->rb_left, type, field)->value; \
			if (node->rb_right && rb_entry(node->rb_right, type, field)->value > most) \
				most = rb_entry(node->rb_right, type, field)->value; \
			if (at->value == most) \
				break; \
			at->value = most; \
		} \
	} \
	static void name##_copy(struct rb_node *old, struct rb_node *node) \
	{ \
		rb_entry(node, type, field)->value = rb_entry(old, type, field)->value; \
	} \
	static void name##_rotate(struct rb_node *old, struct rb_node *node) \
	{ \
		name##_copy(old, node); \
		name##_propagate(old, rb_parent(old)); \
	} \
	scope const struct rb_augment_callbacks name = { name##_propagate, name##_copy, name##_rotate };

/*
 * Intervals from START to LAST, both included, ordered by START. Each node knows the largest LAST
 * below it. The iteration gives those that touch start..last in their order.
 */
#define INTERVAL_TREE_DEFINE(type, field, value_type, value, START, LAST, scope, name) \
	RB_DECLARE_CALLBACKS_MAX(static, name##_augment, type, field, value_type, value, LAST) \
	scope void name##_insert(type *node, struct rb_root_cached *root) \
	{ \
		struct rb_node **link = &root->rb_root.rb_node, *parent = NULL; \
		bool leftmost = true; \
		while (*link) { \
			type *const at = rb_entry(*link, type, field); \
			parent = *link; \
			if (at->value < LAST(node)) \
				at->value = LAST(node); \
			if (START(node) < START(at)) { \
				link = &parent->rb_left; \
			} else { \
				link = &parent->rb_right; \
				leftmost = false; \
			} \
		} \
		node->value = LAST(node); \
		rb_link_node(&node->field, parent, link); \
		rb_insert_augmented_cached(&node->field, root, leftmost, &name##_augment); \
	} \
	scope void name##_remove(type *node, struct rb_root_cached *root) \
	{ \
		rb_erase_augmented_cached(&node->field, root, &name##_augment); \
	} \
	/* The first match in a subtree. If the left side reaches start, it has the match or there is none. */ \
	static type *name##_search(struct rb_node *node, value_type start, value_type last) \
	{ \
		while (node) { \
			type *const at = rb_entry(node, type, field); \
			if (at->value < start) \
				return NULL; \
			if (node->rb_left && rb_entry(node->rb_left, type, field)->value >= start) { \
				node = node->rb_left; \
				continue; \
			} \
			if (START(at) > last) \
				return NULL; \
			if (LAST(at) >= start) \
				return at; \
			node = node->rb_right; \
		} \
		return NULL; \
	} \
	scope type *name##_iter_first(struct rb_root_cached *root, value_type start, value_type last) \
	{ \
		return name##_search(root->rb_root.rb_node, start, last); \
	} \
	scope type *name##_iter_next(type *node, value_type start, value_type last) \
	{ \
		struct rb_node *at = &node->field; \
		for (;;) { \
			struct rb_node *from; \
			type *const found = name##_search(at->rb_right, start, last); \
			if (found) \
				return found; \
			do { \
				from = at; \
				at = rb_parent(at); \
				if (!at) \
					return NULL; \
			} while (at->rb_right == from); \
			node = rb_entry(at, type, field); \
			if (START(node) > last) \
				return NULL; \
			if (LAST(node) >= start) \
				return node; \
		} \
	}

#endif
