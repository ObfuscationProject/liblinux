/* SPDX-License-Identifier: MIT */
/* A program of several modules: their entry functions, the core's level before the drivers'. */
#include "runtime.h"

#define ENTRIES(level) extern const struct ll_entry __start_ll_entries_##level[], __stop_ll_entries_##level[]
ENTRIES(1);
ENTRIES(2);

struct ll_entry_table {
	const struct ll_entry *begin, *end;
};
static const struct ll_entry_table levels[] = {
	{ __start_ll_entries_1, __stop_ll_entries_1 },
	{ __start_ll_entries_2, __stop_ll_entries_2 },
};

int ll_module_init(void)
{
	for (const struct ll_entry_table *level = levels; level < levels + ARRAY_SIZE(levels); ++level)
		for (const struct ll_entry *entry = level->begin; entry < level->end; ++entry) {
			const int error = entry->start ? entry->start() : 0;

			if (!error)
				continue;
			ll_log("module %s answered %d", entry->name, error);
			return error;
		}
	return 0;
}

void ll_module_exit(void)
{
	for (const struct ll_entry_table *level = levels + ARRAY_SIZE(levels); level-- > levels;)
		for (const struct ll_entry *entry = level->end; entry-- > level->begin;)
			if (entry->stop)
				entry->stop();
}
