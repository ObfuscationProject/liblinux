// SPDX-License-Identifier: MIT
// Threads, work, locks and waiting without a driver. This file plays the supervisor's clock and the bus.
#include "runtime.h"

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

ll_net* ll_shared;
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

int ll_net_budget(int weight)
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
    mistake(lock_twice, "a thread waits for a lock that it holds");
    mistake(sleep_with_lock, "BUG_ON");
    mistake(unlock_foreign, "BUG_ON");
    mistake(flush_own, "BUG_ON");
#ifndef __SANITIZE_ADDRESS__
    mistake(overflow, "a thread needs a larger stack");
#endif
    free(heap);
    printf("liblinux scope=hosted threads=pass work=pass locks=pass waiting=pass mistakes=pass\n");
    return 0;
}
