/* SPDX-License-Identifier: MIT */
/*
 * Red-black trees. No red node has a red child, and every way down meets the same number of black
 * ones. Both changes below repair one of these rules on the way up.
 */
#include <ll/tree.h>

#define BLACK 1ul

static bool black(const struct rb_node *node)
{
	return !node || node->parent & BLACK;
}

static void color(struct rb_node *node, unsigned long value)
{
	node->parent = (node->parent & ~BLACK) | value;
}

static void adopt(struct rb_node *node, struct rb_node *parent)
{
	if (node)
		node->parent = (unsigned long)parent | (node->parent & BLACK);
}

static struct rb_node **link_of(struct rb_node *node, struct rb_node *parent, struct rb_root *root)
{
	return !parent ? &root->rb_node : parent->rb_left == node ? &parent->rb_left : &parent->rb_right;
}

/* The child on one side takes the place of a node, which becomes its child on the other side. */
static struct rb_node *rotate(struct rb_node *node, bool left, struct rb_root *root,
			      const struct rb_augment_callbacks *augment)
{
	struct rb_node *const parent = rb_parent(node), *const up = left ? node->rb_right : node->rb_left;
	struct rb_node *const middle = left ? up->rb_left : up->rb_right;

	*link_of(node, parent, root) = up;
	adopt(up, parent);
	if (left) {
		node->rb_right = middle;
		up->rb_left = node;
	} else {
		node->rb_left = middle;
		up->rb_right = node;
	}
	adopt(middle, node);
	adopt(node, up);
	if (augment)
		augment->rotate(node, up);
	return up;
}

void rb_insert_augmented(struct rb_node *node, struct rb_root *root, const struct rb_augment_callbacks *augment)
{
	struct rb_node *parent;

	color(node, 0);
	/* Only this node and its parent may both be red. */
	while ((parent = rb_parent(node)) && !black(parent)) {
		struct rb_node *const above = rb_parent(parent);
		const bool left = above->rb_left == parent;
		struct rb_node *const uncle = left ? above->rb_right : above->rb_left;

		if (!black(uncle)) {
			color(parent, BLACK);
			color(uncle, BLACK);
			color(above, 0);
			node = above;
			continue;
		}
		if (node == (left ? parent->rb_right : parent->rb_left))
			parent = rotate(parent, left, root, augment);
		color(parent, BLACK);
		color(above, 0);
		rotate(above, !left, root, augment);
		break;
	}
	color(root->rb_node, BLACK);
}

void rb_erase_augmented(struct rb_node *node, struct rb_root *root, const struct rb_augment_callbacks *augment)
{
	struct rb_node *parent = rb_parent(node), *child, *changed;
	struct rb_node **const link = link_of(node, parent, root);
	bool lost;

	if (node->rb_left && node->rb_right) {
		/* The next node has no left child. It leaves its place and takes that of the erased one. */
		struct rb_node *next = node->rb_right;

		while (next->rb_left)
			next = next->rb_left;
		child = next->rb_right;
		lost = black(next);
		changed = rb_parent(next);
		if (changed == node) {
			changed = next;
		} else {
			changed->rb_left = child;
			adopt(child, changed);
			next->rb_right = node->rb_right;
			adopt(next->rb_right, next);
		}
		next->rb_left = node->rb_left;
		adopt(next->rb_left, next);
		next->parent = node->parent;
		*link = next;
		if (augment)
			augment->copy(node, next);
	} else {
		child = node->rb_left ? node->rb_left : node->rb_right;
		lost = black(node);
		changed = parent;
		*link = child;
		adopt(child, parent);
	}
	/* The copied value may be too large, also above the place where the shape changed. */
	if (augment)
		for (struct rb_node *at = changed; at; at = rb_parent(at))
			augment->propagate(at, rb_parent(at));
	/* The ways through child have one black node too few. */
	for (parent = changed; lost && parent && black(child); parent = rb_parent(child)) {
		const bool left = parent->rb_left == child;
		struct rb_node *other = left ? parent->rb_right : parent->rb_left;

		if (!black(other)) {
			color(other, BLACK);
			color(parent, 0);
			rotate(parent, left, root, augment);
			other = left ? parent->rb_right : parent->rb_left;
		}
		if (black(other->rb_left) && black(other->rb_right)) {
			color(other, 0);
			child = parent;
			continue;
		}
		if (black(left ? other->rb_right : other->rb_left)) {
			color(left ? other->rb_left : other->rb_right, BLACK);
			color(other, 0);
			other = rotate(other, !left, root, augment);
		}
		color(other, parent->parent & BLACK);
		color(parent, BLACK);
		color(left ? other->rb_right : other->rb_left, BLACK);
		rotate(parent, left, root, augment);
		return;
	}
	if (lost && child)
		color(child, BLACK);
}

struct rb_node *rb_first(const struct rb_root *root)
{
	struct rb_node *node = root->rb_node;

	while (node && node->rb_left)
		node = node->rb_left;
	return node;
}

struct rb_node *rb_last(const struct rb_root *root)
{
	struct rb_node *node = root->rb_node;

	while (node && node->rb_right)
		node = node->rb_right;
	return node;
}

struct rb_node *rb_next(const struct rb_node *node)
{
	const struct rb_node *from;

	if (RB_EMPTY_NODE(node))
		return NULL;
	if (node->rb_right) {
		const struct rb_root right = { node->rb_right };

		return rb_first(&right);
	}
	do {
		from = node;
		node = rb_parent(node);
	} while (node && node->rb_right == from);
	return (struct rb_node *)node;
}

struct rb_node *rb_prev(const struct rb_node *node)
{
	const struct rb_node *from;

	if (RB_EMPTY_NODE(node))
		return NULL;
	if (node->rb_left) {
		const struct rb_root left = { node->rb_left };

		return rb_last(&left);
	}
	do {
		from = node;
		node = rb_parent(node);
	} while (node && node->rb_left == from);
	return (struct rb_node *)node;
}
