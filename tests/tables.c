// SPDX-License-Identifier: MIT
// Lists, trees and number tables against simple arrays that must give the same answers.
#include "runtime.h"

#include <ll/idr.h>
#include <ll/tree.h>

int printf(const char*, ...);
void exit(int) __noreturn;
void* aligned_alloc(size_t, size_t);
void free(void*);

#define CHECK(condition) \
    do \
    { \
        if (!(condition)) \
        { \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            exit(1); \
        } \
    } while (0)

void ll_panic(const char* reason)
{
    printf("panic: %s\n", reason);
    exit(1);
}

void ll_service_log(const char* line)
{
    (void)line;
}

void ll_host_log(const char* line)
{
    printf("%s\n", line);
}

void ll_refuse(const char* text)
{
    ll_panic(text);
}

static u32 seed = 1;

static u32 random_below(u32 limit)
{
    seed = seed * 1103515245 + 12345;
    return (seed >> 8) % limit;
}

struct item
{
    struct list_head entry;
    struct rb_node node;
    unsigned long first, last, most;
    bool there;
};

#define FIRST(item) ((item)->first)
#define LAST(item) ((item)->last)
INTERVAL_TREE_DEFINE(struct item, node, unsigned long, most, FIRST, LAST, static, span)

static int by_first(void* data, const struct list_head* a, const struct list_head* b)
{
    (void)data;
    return (int)list_entry(a, struct item, entry)->first - (int)list_entry(b, struct item, entry)->first;
}

static void lists(void)
{
    static struct item items[200];
    for (unsigned count = 0; count <= 200; count += 1 + count / 7)
    {
        LIST_HEAD(list);
        for (unsigned i = 0; i < count; ++i)
        {
            items[i] = (struct item){.first = random_below(40), .last = i};
            list_add_tail(&items[i].entry, &list);
        }
        list_sort(NULL, &list, by_first);
        const struct item *at, *before = NULL;
        unsigned seen = 0;
        list_for_each_entry(at, &list, entry)
        {
            CHECK(at->entry.next->prev == &at->entry && at->entry.prev->next == &at->entry);
            CHECK(!before || before->first < at->first || (before->first == at->first && before->last < at->last));
            before = at;
            ++seen;
        }
        CHECK(seen == count);
    }
}

// The number of black nodes on every way down, with all rules checked.
static unsigned height(const struct rb_node* node, const struct rb_node* parent, unsigned long* most)
{
    *most = 0;
    if (!node)
        return 1;
    const struct item* item = rb_entry(node, struct item, node);
    unsigned long left, right;
    const unsigned a = height(node->rb_left, node, &left), b = height(node->rb_right, node, &right);
    const bool red = !(node->parent & 1);
    CHECK(rb_parent(node) == parent && a == b && item->there);
    CHECK(!red || (parent && parent->parent & 1));
    *most = max(item->last, max(left, right));
    CHECK(item->most == *most);
    return a + !red;
}

static void trees(void)
{
    enum { COUNT = 150 };
    static struct item items[COUNT];
    struct rb_root_cached root = RB_ROOT_CACHED;
    for (unsigned turn = 0; turn < 20000; ++turn)
    {
        struct item* item = &items[random_below(turn / 4000 % 2 ? COUNT : COUNT / 10)];
        if (item->there)
        {
            span_remove(item, &root);
            item->there = false;
        }
        else
        {
            item->first = random_below(1000);
            item->last = item->first + random_below(random_below(10) ? 20 : 500);
            item->there = true;
            span_insert(item, &root);
        }
        unsigned long most;
        (void)height(root.rb_root.rb_node, NULL, &most);
        unsigned there = 0, seen = 0;
        for (unsigned i = 0; i < COUNT; ++i)
            there += items[i].there;
        const struct rb_node* before = NULL;
        CHECK(rb_first_cached(&root) == rb_first(&root.rb_root));
        for (struct rb_node* at = rb_first(&root.rb_root); at; at = rb_next(at))
        {
            CHECK(rb_prev(at) == before);
            CHECK(!before || FIRST(rb_entry(before, struct item, node)) <= FIRST(rb_entry(at, struct item, node)));
            before = at;
            ++seen;
        }
        CHECK(seen == there && rb_last(&root.rb_root) == before);

        const unsigned long from = random_below(1000), to = from + random_below(100);
        unsigned wanted = 0, found = 0;
        for (unsigned i = 0; i < COUNT; ++i)
            wanted += items[i].there && items[i].first <= to && items[i].last >= from;
        for (struct item* at = span_iter_first(&root, from, to); at; at = span_iter_next(at, from, to))
        {
            CHECK(at->first <= to && at->last >= from);
            ++found;
        }
        CHECK(found == wanted);
    }
}

static int count_entry(int id, void* pointer, void* data)
{
    CHECK(pointer && id >= 0);
    return ++*(int*)data == 1000 ? 7 : 0;
}

static void numbers(void)
{
    enum { COUNT = 9000 };
    static bool there[COUNT];
    static int value;
    DEFINE_IDA(ida);
    unsigned full = 0;
    for (unsigned turn = 0; turn < 60000; ++turn)
    {
        if (random_below(100) < (turn < 30000 ? 70u : 35u))
        {
            const unsigned low = random_below(4) ? 0 : random_below(COUNT - 1);
            unsigned wanted = low;
            while (wanted < COUNT && there[wanted])
                ++wanted;
            const int id = ida_alloc_range(&ida, low, COUNT - 1, GFP_KERNEL);
            CHECK(id == (wanted < COUNT ? (int)wanted : -ENOSPC));
            if (id >= 0)
                there[id] = true;
            else
                ++full;
        }
        else
        {
            const unsigned id = random_below(COUNT);
            if (there[id])
                ida_free(&ida, id);
            there[id] = false;
        }
        const unsigned from = random_below(COUNT);
        unsigned long at = from;
        unsigned wanted = from;
        while (wanted < COUNT && !there[wanted])
            ++wanted;
        CHECK(ll_index_next(&ida.index, &at) == (wanted < COUNT) && (wanted == COUNT || at == wanted));
    }
    CHECK(full);
    for (unsigned i = 0; i < COUNT; ++i)
        if (there[i])
            ida_free(&ida, i);
    CHECK(ida_is_empty(&ida) && !ll_heap_used());

    struct idr idr;
    idr_init_base(&idr, 1);
    CHECK(idr_is_empty(&idr) && idr_alloc(&idr, NULL, 0, 0, GFP_KERNEL) == 1 && !idr_find(&idr, 1));
    CHECK(idr_alloc(&idr, &value, 0, 0, GFP_KERNEL) == 2 && idr_find(&idr, 2) == &value);
    CHECK(!idr_replace(&idr, &there[0], 1) && idr_find(&idr, 1) == &there[0]);
    CHECK(PTR_ERR(idr_replace(&idr, &value, 3)) == -ENOENT && idr_alloc(&idr, &value, 1, 3, GFP_KERNEL) == -ENOSPC);
    CHECK(idr_alloc(&idr, &value, 70000, 70001, GFP_KERNEL) == 70000 && !idr_find(&idr, 69999) && !idr_find(&idr, ~0ul));
    CHECK(idr_alloc_cyclic(&idr, &value, 1, 5, GFP_KERNEL) == 3 && idr_alloc_cyclic(&idr, &value, 1, 5, GFP_KERNEL) == 4);
    CHECK(idr_remove(&idr, 3) == &value && idr_alloc_cyclic(&idr, &value, 1, 5, GFP_KERNEL) == 3);
    CHECK(idr_remove(&idr, 3) == &value && !idr_remove(&idr, 3));
    int id, seen = 0;
    const bool* entry;
    idr_for_each_entry(&idr, entry, id)
        seen += id;
    CHECK(seen == 1 + 2 + 4 + 70000);
    seen = 998;
    CHECK(idr_for_each(&idr, count_entry, &seen) == 7 && seen == 1000);
    idr_destroy(&idr);
    CHECK(idr_is_empty(&idr) && !ll_heap_used());

    struct xarray xa;
    u32 name = 0;
    unsigned long at;
    void* found;
    xa_init_flags(&xa, XA_FLAGS_ALLOC1);
    CHECK(!xa_alloc(&xa, &name, &value, xa_limit_32b, GFP_KERNEL) && name == 1);
    CHECK(!xa_store(&xa, ~0ul, &there[0], GFP_KERNEL) && xa_load(&xa, ~0ul) == &there[0]);
    CHECK(xa_store(&xa, 1, &there[1], GFP_KERNEL) == &value && xa_alloc(&xa, &name, &value, XA_LIMIT(1, 1), 0) == -EBUSY);
    seen = 0;
    xa_for_each(&xa, at, found)
    {
        CHECK(found == (at == 1 ? &there[1] : &there[0]));
        if (++seen == 2)
            break;
    }
    CHECK(seen == 2 && xa_erase(&xa, ~0ul) == &there[0]);
    // A number that was given out stays taken without a pointer, until it is erased.
    CHECK(xa_store(&xa, 1, NULL, 0) == &there[1] && !xa_load(&xa, 1) && !xa_empty(&xa));
    CHECK(xa_alloc(&xa, &name, NULL, xa_limit_32b, GFP_KERNEL) == 0 && name == 2 && !xa_load(&xa, 2));
    xa_for_each(&xa, at, found)
        CHECK(!"an entry without a pointer");
    CHECK(!xa_erase(&xa, 1) && !xa_erase(&xa, 2) && xa_empty(&xa));
    CHECK(!ll_heap_used());
}

int main(void)
{
    enum { PAGES = 256 };
    void* heap = aligned_alloc(65536, PAGES * PAGE_SIZE);
    CHECK(heap);
    ll_heap_init(heap, PAGES * PAGE_SIZE);
    lists();
    trees();
    numbers();
    free(heap);
    printf("liblinux scope=hosted lists=pass trees=pass numbers=pass\n");
    return 0;
}
