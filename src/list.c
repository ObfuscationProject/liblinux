/* SPDX-License-Identifier: MIT */
/* Sorting a list. */
#include <ll/list.h>

static void take(struct list_head *from, size_t count, struct list_head *to)
{
	while (count-- && !list_empty(from))
		list_move_tail(from->next, to);
}

/* Joins sorted runs of 1, 2, 4, ... elements until a single one is left. */
void list_sort(void *data, struct list_head *list, list_cmp_func_t compare)
{
	for (size_t run = 1, runs = 2; runs > 1; run *= 2) {
		LIST_HEAD(sorted);

		for (runs = 0; !list_empty(list); ++runs) {
			LIST_HEAD(left);
			LIST_HEAD(right);

			take(list, run, &left);
			take(list, run, &right);
			while (!list_empty(&left) && !list_empty(&right))
				take(compare(data, left.next, right.next) > 0 ? &right : &left, 1, &sorted);
			list_splice_tail(&left, &sorted);
			list_splice_tail(&right, &sorted);
		}
		list_splice(&sorted, list);
	}
}
