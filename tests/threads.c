// SPDX-License-Identifier: MIT
// Threads, work, locks and waiting without a driver. This file plays the supervisor's clock and the bus.
#include "runtime.h"

#include <ll/lock.h>
#include <ll/time.h>

int printf(const char*, ...);
int fork(void);
int waitpid(int, int*, int);
int fflush(void*);
void _exit(int) __noreturn;
void* aligned_alloc(size_t, size_t);
void free(void*);

static __noreturn void leave(int status)
{
    fflush(NULL);
    _exit(status);
}

#define CHECK(condition) \
    do \
    { \
        if (!(condition)) \
        { \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            leave(1); \
        } \
    } while (0)

u64 ll_device, ll_generation;
static u64 ticks, calls, parked;
static const char* expected;

// Ends a process that was started to make this mistake.
void ll_panic(const char* reason)
{
    const bool right = expected && strlen(reason) >= strlen(expected) && !memcmp(reason, expected, strlen(expected));
    if (!right)
        printf("panic: %s\n", reason);
    leave(right ? 7 : 1);
}

void ll_service_log(const char* line)
{
    (void)line;
}

void ll_host_log(const char* line)
{
    (void)line;
}

void ll_refuse(const char* text)
{
    ll_panic(text);
}

void ll_wait(u32 most)
{
    CHECK(most && current->comm[0] == 'm');
    parked = ++calls;
    // Once in a while an event comes earlier than the timer.
    ticks += calls % 5 ? most : 1;
    jiffies = ticks;
}

u32 ll_request(ll_message* message)
{
    ++calls;
    CHECK(message->operation == LL_CLOCK);
    message->value = ticks * LL_TICK_NS;
    message->auxiliary = 0;
    return 0;
}

u64 ll_call(u16 operation, u64 handle, u32 offset, u64 value, u64* result)
{
    ll_message message = {.operation = operation, .handle = handle, .offset = offset, .value = value};
    (void)result, (void)ll_request(&message);
    // A delay turns round until the clock moves.
    ticks += !(calls % 16);
    return message.value;
}

bool ll_busy(void)
{
    return calls - parked > 256;
}

void ll_bus_slice(void)
{
}

int ll_service_budget(int weight)
{
    return weight;
}

static void idle(unsigned turns)
{
    while (turns--)
    {
        (void)ll_exec_run();
        ll_wait(ll_exec_next(25));
    }
}

static char trace[256];
static unsigned traced;

static void note(char what)
{
    CHECK(traced < sizeof(trace) - 1);
    trace[traced++] = what;
    trace[traced] = 0;
}

static bool traces(const char* text)
{
    const bool same = !strcmp(trace, text);
    if (!same)
        printf("expected %s, traced %s\n", text, trace);
    traced = 0;
    trace[0] = 0;
    return same;
}

struct job
{
    struct work_struct work;
    struct mutex* lock;
    char name;
    unsigned sleep, again;
};

static void run_job(struct work_struct* work)
{
    struct job* job = container_of(work, struct job, work);
    if (job->lock)
        mutex_lock(job->lock);
    note(job->name);
    if (job->sleep)
        msleep(job->sleep);
    note((char)(job->name + 32));
    if (job->lock)
        mutex_unlock(job->lock);
    if (job->again)
    {
        --job->again;
        (void)schedule_work(work);
    }
}

static struct job job(char name, unsigned sleep)
{
    struct job made = {.name = name, .sleep = sleep};
    INIT_WORK(&made.work, run_job);
    return made;
}

static void start(struct job* job)
{
    // The list of an item has its own address in it.
    INIT_LIST_HEAD(&job->work.entry);
    CHECK(schedule_work(&job->work) && !schedule_work(&job->work));
}

static void free_itself(struct work_struct* work)
{
    memset(work, 0xa5, sizeof(*work));
    kfree(work);
    note('f');
}

static void work_items(void)
{
    struct job a = job('A', 100), b = job('B', 0), c = job('C', 30);

    // The others run while the first sleeps.
    start(&a), start(&b), start(&c);
    CHECK(flush_work(&a.work) && !flush_work(&a.work) && traces("ABbCca"));
    idle(3);
    CHECK(!ll_heap_used());
    // An item that is queued again while it runs never runs twice at once, and a flush ends.
    a.again = 1000;
    start(&a);
    CHECK(flush_work(&a.work) && a.again < 1000);
    msleep(20);
    CHECK(flush_work(&a.work) && a.again > 900);
    // Cancelling waits for the function, which may not start it again.
    msleep(20);
    traced = 0;
    (void)cancel_work_sync(&a.work);
    CHECK(traces("a"));
    idle(20);
    CHECK(traces("") && !a.work.pending && !flush_work(&a.work));
    // Out of the queue before it started.
    a.again = 0;
    start(&a);
    CHECK(cancel_work_sync(&a.work) && !cancel_work_sync(&a.work));
    CHECK(!disable_work_sync(&a.work) && !schedule_work(&a.work) && enable_work(&a.work));
    idle(3);
    CHECK(traces(""));
    struct work_struct* own = kmalloc(sizeof(*own), GFP_KERNEL);
    INIT_WORK(own, free_itself);
    CHECK(schedule_work(own));
    idle(1);
    CHECK(traces("f") && !ll_heap_used());

    struct delayed_work late;
    INIT_DELAYED_WORK(&late, run_job);
    const unsigned long begin = jiffies;
    struct job d = job('D', 0);
    late.work = d.work;
    INIT_LIST_HEAD(&late.work.entry);
    CHECK(schedule_delayed_work(&late, 40) && !schedule_delayed_work(&late, 1) && cancel_delayed_work_sync(&late));
    msleep(1000);
    CHECK(jiffies - begin >= 100 && traces(""));
}

static void many_sleepers(void)
{
    struct job jobs[24];
    unsigned left = 24;
    for (unsigned i = 0; i < 24; ++i)
    {
        jobs[i] = job('A' + i, 50);
        start(&jobs[i]);
    }
    const unsigned long begin = jiffies;
    for (unsigned i = 0; i < 24; ++i)
        left -= flush_work(&jobs[i].work) || jobs[i].work.starts == 1;
    // At most sixteen at a time.
    CHECK(!left && traced == 48 && jiffies - begin < 40);
    traced = 0;
    idle(5);
    CHECK(!ll_heap_used());

    // Without memory for another thread all of it is done by the first.
    void* blocks[1024];
    unsigned count = 0;
    while ((blocks[count] = kmalloc(PAGE_SIZE, GFP_KERNEL)))
        ++count;
    for (unsigned i = 0; i < 4; ++i)
    {
        jobs[i] = job('A' + i, 20);
        start(&jobs[i]);
    }
    for (unsigned i = 0; i < 4; ++i)
        CHECK(flush_work(&jobs[i].work));
    CHECK(traces("AaBbCcDd"));
    while (count)
        kfree(blocks[--count]);
}

static void locks(void)
{
    static DEFINE_MUTEX(lock);
    struct job a = job('A', 60), b = job('B', 20), c = job('C', 0);
    a.lock = b.lock = c.lock = &lock;
    start(&a), start(&b), start(&c);
    idle(1);
    CHECK(mutex_is_locked(&lock) && !mutex_trylock(&lock));
    // In the order in which they came, the main thread last.
    mutex_lock(&lock);
    CHECK(traces("AaBbCc") && lock.owner == current);
    mutex_unlock(&lock);
    CHECK(mutex_trylock(&lock));
    mutex_unlock(&lock);
    mutex_destroy(&lock);
}

static struct completion event;
static DECLARE_WAIT_QUEUE_HEAD(queue);
static unsigned level;
static DEFINE_MUTEX(held);

static void waiter(void* data)
{
    const char name = *(const char*)data;
    wait_for_completion(&event);
    note(name);
}

static void interrupted(void* data)
{
    (void)data;
    note(wait_for_completion_interruptible(&event) == -ERESTARTSYS ? 'i' : '?');
    note(wait_event_interruptible(queue, level > 5) == -ERESTARTSYS ? 'w' : '?');
    note(mutex_lock_interruptible(&held) == -EINTR ? 'm' : '?');
}

static void exclusive(void* data)
{
    DEFINE_WAIT(entry);
    prepare_to_wait_exclusive(&queue, &entry, TASK_UNINTERRUPTIBLE);
    schedule();
    finish_wait(&queue, &entry);
    note(*(const char*)data);
}

static void shared(void* data)
{
    wait_event(queue, level > 0);
    note(*(const char*)data);
}

static void waiting(void)
{
    init_completion(&event);
    CHECK(!try_wait_for_completion(&event));
    unsigned long begin = jiffies;
    CHECK(!wait_for_completion_timeout(&event, 7) && jiffies - begin >= 7);
    complete(&event);
    CHECK(wait_for_completion_timeout(&event, 7) == 7 && !try_wait_for_completion(&event));

    CHECK(ll_thread_create(waiter, "1", "one") && ll_thread_create(waiter, "2", "two"));
    CHECK(ll_thread_create(waiter, "3", "three"));
    idle(2);
    complete(&event);
    idle(1);
    CHECK(traces("1"));
    complete_all(&event);
    idle(1);
    CHECK(traces("23") && try_wait_for_completion(&event) && try_wait_for_completion(&event));
    reinit_completion(&event);

    begin = jiffies;
    CHECK(!wait_event_timeout(queue, level > 0, 30) && jiffies - begin >= 30);
    CHECK(ll_thread_create(exclusive, "x", "x") && ll_thread_create(exclusive, "y", "y"));
    CHECK(ll_thread_create(shared, "s", "s") && ll_thread_create(shared, "t", "t"));
    idle(2);
    level = 1;
    wake_up(&queue);
    idle(1);
    CHECK(traces("tsx") && waitqueue_active(&queue));
    wake_up_interruptible(&queue);
    idle(2);
    CHECK(traces(""));
    wake_up_all(&queue);
    idle(1);
    CHECK(traces("y") && !waitqueue_active(&queue));
    CHECK(wait_event_timeout(queue, level > 0, 30) == 30 && wait_event_interruptible(queue, level > 0) == 0);

    mutex_lock(&held);
    struct task_struct* task = ll_thread_create(interrupted, NULL, "interrupted");
    idle(2);
    CHECK(task && traces(""));
    task->signalled = true;
    CHECK(wake_up_process(task) && !wake_up_process(task));
    idle(1);
    CHECK(traces("iwm"));
    mutex_unlock(&held);
    CHECK(!mutex_is_locked(&held));

    // A sleep is never shorter than asked, also when events come in between.
    for (unsigned long ms = 2; ms < 400; ms += 37)
    {
        const u64 from = ticks;
        msleep(ms);
        CHECK((ticks - from) * 10 >= ms);
    }
    begin = jiffies;
    CHECK(!schedule_timeout_uninterruptible(12) && jiffies - begin >= 12);
    CHECK(!ll_heap_used());
}

// Threads that each want some of the locks, in an order of their own.
enum { LOCKS = 6, WANTERS = 9 };
static DEFINE_WW_CLASS(requests);
static struct ww_mutex many[LOCKS];
static struct wanter
{
    u32 seed;
    unsigned rounds, retries;
} wanters[WANTERS];
static unsigned holder[LOCKS], unfinished;

static u32 roll(struct wanter* self, u32 limit)
{
    self->seed = self->seed * 1103515245 + 12345;
    return (self->seed >> 8) % limit;
}

static void want(void* data)
{
    struct wanter* self = data;
    const unsigned name = (unsigned)(self - wanters) + 1;
    while (self->rounds--)
    {
        unsigned order[LOCKS], count = 2 + roll(self, LOCKS - 1), slow = LOCKS;
        for (unsigned i = 0; i < LOCKS; ++i)
        {
            const unsigned other = roll(self, i + 1);
            order[i] = order[other];
            order[other] = i;
        }
        if (name == WANTERS)
        {
            // One of them never says for which request it takes a lock.
            CHECK(!ww_mutex_lock(&many[order[0]], NULL));
            msleep(10);
            ww_mutex_unlock(&many[order[0]]);
            continue;
        }
        struct ww_acquire_ctx ctx;
        bool mine[LOCKS] = {false};
        ww_acquire_init(&ctx, &requests);
        for (;;)
        {
            int result = 0;
            if (slow != LOCKS)
            {
                ww_mutex_lock_slow(&many[slow], &ctx);
                mine[slow] = true;
            }
            for (unsigned i = 0; i < count && !result; ++i)
            {
                result = ww_mutex_lock(&many[order[i]], &ctx);
                CHECK(!result || (result == -EALREADY && mine[order[i]]) || result == -EDEADLK);
                if (result == -EALREADY)
                    result = 0;
                else if (!result)
                    mine[order[i]] = true;
                else
                    slow = order[i];
                if (!roll(self, 3))
                    msleep(10);
            }
            for (unsigned i = 0; i < LOCKS; ++i)
                if (mine[i])
                {
                    CHECK(!holder[i] || !result);
                    if (!result)
                    {
                        CHECK(!holder[i]);
                        holder[i] = name;
                    }
                }
            if (!result)
                msleep(10);
            for (unsigned i = 0; i < LOCKS; ++i)
                if (mine[i])
                {
                    CHECK(result || holder[i] == name);
                    holder[i] = 0;
                    mine[i] = false;
                    ww_mutex_unlock(&many[i]);
                }
            if (!result)
                break;
            ++self->retries;
        }
        ww_acquire_fini(&ctx);
    }
    --unfinished;
}

static void request_locks(void)
{
    unsigned retries = 0;
    for (unsigned i = 0; i < LOCKS; ++i)
        ww_mutex_init(&many[i], &requests);
    for (unsigned i = 0; i < WANTERS; ++i)
    {
        wanters[i] = (struct wanter){.seed = i * 77 + 1, .rounds = 60};
        CHECK(ll_thread_create(want, &wanters[i], "wanter"));
        ++unfinished;
    }
    for (unsigned turns = 0; unfinished; ++turns)
    {
        CHECK(turns < 200000);
        idle(1);
    }
    for (unsigned i = 0; i < WANTERS; ++i)
        retries += wanters[i].retries;
    for (unsigned i = 0; i < LOCKS; ++i)
        ww_mutex_destroy(&many[i]);
    // Both ways through the lock were taken.
    CHECK(retries > 20);
    idle(1);
    CHECK(!ll_heap_used());
}

static DEFINE_SRCU(section);
static DECLARE_RWSEM(shared_lock);

static void reader(void* data)
{
    const char name = *(const char*)data;
    const int index = srcu_read_lock(&section);
    msleep(name == 'r' ? 60 : 120);
    note(name);
    srcu_read_unlock(&section, index);
}

static void read_shared(void* data)
{
    down_read(&shared_lock);
    note(*(const char*)data);
    msleep(40);
    up_read(&shared_lock);
}

static struct rcu_head* reused;

static void after_readers(struct rcu_head* head)
{
    CHECK(head == reused && ll_exec_atomic());
    note('g');
}

static void readers(void)
{
    CHECK(ll_thread_create(reader, "r", "reader"));
    idle(1);
    // It waits for those that have begun and not for later ones.
    synchronize_srcu(&section);
    CHECK(traces("r"));
    CHECK(ll_thread_create(reader, "s", "reader"));
    idle(1);
    const int own = srcu_read_lock(&section);
    srcu_read_unlock(&section, own);
    synchronize_srcu(&section);
    synchronize_srcu(&section);
    CHECK(traces("s"));

    CHECK(ll_thread_create(read_shared, "a", "reader") && ll_thread_create(read_shared, "b", "reader"));
    idle(1);
    CHECK(traces("ab") && shared_lock.readers == 2);
    down_write(&shared_lock);
    CHECK(!shared_lock.readers && ll_thread_create(read_shared, "c", "reader"));
    msleep(30);
    CHECK(traces(""));
    up_write(&shared_lock);
    idle(1);
    CHECK(traces("c"));
    idle(20);
    CHECK(!shared_lock.readers);

    // What a reader gives away stays until it sleeps.
    struct rcu_head head;
    struct
    {
        int value;
        struct rcu_head rcu;
    }* element = kmalloc(sizeof(*element), GFP_KERNEL);
    CHECK(element);
    element->value = 5;
    reused = &head;
    rcu_read_lock();
    call_rcu(&head, after_readers);
    kfree_rcu(element, rcu);
    CHECK(element->value == 5 && traces(""));
    rcu_read_unlock();
    idle(1);
    CHECK(traces("g") && !ll_heap_used());
}

static void run_late(struct work_struct* work)
{
    CHECK(!to_delayed_work(work)->armed);
    note('E');
}

static void queues(void)
{
    struct workqueue_struct *one = alloc_ordered_workqueue("one", 0), *wide = alloc_workqueue("wide", 0, 0);
    struct job a = job('A', 50), b = job('B', 0), c = job('C', 0), d = job('D', 0);
    struct delayed_work late;
    CHECK(one && wide);
    INIT_LIST_HEAD(&a.work.entry), INIT_LIST_HEAD(&b.work.entry);
    INIT_LIST_HEAD(&c.work.entry), INIT_LIST_HEAD(&d.work.entry);
    // In one queue they wait for each other, and the common one goes on.
    CHECK(queue_work(one, &a.work) && queue_work(one, &b.work) && queue_work(wide, &c.work) && schedule_work(&d.work));
    flush_workqueue(wide);
    CHECK(traces("ACcDd") || traces("ACc"));
    traced = 0;
    flush_workqueue(one);
    CHECK(trace[traced - 3] == 'a' && trace[traced - 2] == 'B' && trace[traced - 1] == 'b');
    traced = 0;
    // An item that was taken back is not waited for.
    CHECK(queue_work(one, &a.work) && cancel_work_sync(&a.work) && !one->waiting);
    flush_workqueue(one);
    INIT_DELAYED_WORK(&late, run_late);
    const unsigned long begin = jiffies;
    CHECK(!mod_delayed_work(one, &late, 5) && mod_delayed_work(one, &late, 1000) && flush_delayed_work(&late));
    CHECK(jiffies - begin < 5 && traces("E"));
    destroy_workqueue(one);
    destroy_workqueue(wide);
    idle(20);
    CHECK(!ll_heap_used());
}

static void lock_twice(void)
{
    mutex_lock(&held);
    mutex_lock(&held);
}

static void sleep_with_lock(void)
{
    static DEFINE_SPINLOCK(lock);
    spin_lock(&lock);
    msleep(20);
}

static void unlock_foreign(void)
{
    struct job a = job('A', 100);
    a.lock = &held;
    start(&a);
    idle(1);
    mutex_unlock(&held);
}

static void wait_itself(struct work_struct* work)
{
    (void)flush_work(work);
}

static void flush_own(void)
{
    static struct work_struct work;
    INIT_WORK(&work, wait_itself);
    (void)schedule_work(&work);
    idle(2);
}

#ifndef __SANITIZE_ADDRESS__
static unsigned deep(unsigned depth)
{
    volatile char room[200];
    for (unsigned i = 0; i < sizeof(room); ++i)
        room[i] = (char)depth;
    return depth ? deep(depth - 1) + (unsigned char)room[depth % 200] : 0;
}

static void use_stack(void* data)
{
    // A little more than the stack has. What lies below is a free page.
    const uintptr_t end = (uintptr_t)current->stack;
    unsigned depth = 0;
    (void)data;
    while ((uintptr_t)__builtin_frame_address(0) - depth * 200ul > end)
        ++depth;
    note(deep(depth) ? 'd' : 'D');
}

static void overflow(void)
{
    // The first thread has a stack that is not in the heap.
    CHECK(ll_thread_create(shared, "a", "first"));
    void* below = kmalloc(8 * PAGE_SIZE, GFP_KERNEL);
    CHECK(below && ll_thread_create(use_stack, NULL, "deep"));
    kfree(below);
    idle(2);
}
#endif

static void mistake(void (*make)(void), const char* reason)
{
    int status = 0;
    fflush(NULL);
    const int child = fork();
    if (!child)
    {
        expected = reason;
        make();
        leave(1);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child);
    if (status != 7 << 8)
        printf("wanted: %s, status %x\n", reason, (unsigned)status);
    CHECK(status == 7 << 8);
}

int main(void)
{
    enum { PAGES = 256 };
    void* heap = aligned_alloc(65536, PAGES * PAGE_SIZE);
    CHECK(heap);
    ll_heap_init(heap, PAGES * PAGE_SIZE);
    ll_exec_init();
    ll_time_init();
    work_items();
    many_sleepers();
    locks();
    waiting();
    request_locks();
    readers();
    queues();
    mistake(lock_twice, "a thread waits for a lock that it holds");
    mistake(sleep_with_lock, "BUG_ON");
    mistake(unlock_foreign, "BUG_ON");
    mistake(flush_own, "BUG_ON");
#ifndef __SANITIZE_ADDRESS__
    mistake(overflow, "a thread needs a larger stack");
#endif
    free(heap);
    printf("liblinux scope=hosted threads=pass work=pass locks=pass waiting=pass readers=pass mistakes=pass\n");
    return 0;
}
