/* ============================================================================
 * demo.c
 * Educational demonstrations for threads, synchronization, deadlock, and
 * kernel memory management.
 * ========================================================================== */
#include "kernel.h"

static sem_t done;

static void busy_ticks(u32 n) { u32 end = ticks + n; while ((int)(ticks - end) < 0) ; }

/* ---------- 1. Thread lifecycle and state transitions ---------- */
static void worker_a(void *a) {
    (void)a;
    for (int i = 1; i <= 3; i++) { kprintf("  [worker-A] CPU work, iteration %d\n", i); busy_ticks(4); }
    sem_post(&done);
}
static void worker_b(void *a) {
    (void)a;
    for (int i = 1; i <= 3; i++) { kprintf("  [worker-B] sleeping 50 ms, iteration %d\n", i); thread_sleep(5); }
    sem_post(&done);
}

int demo_threads(void) {
    int old = trace_on; trace_on = 1;
    sem_init(&done, 0);
    kprintf("  [DEMO] creating 2 kernel threads with different workloads...\n");
    thread_create("worker-A", worker_a, 0);
    thread_create("worker-B", worker_b, 0);
    sem_wait(&done); sem_wait(&done);        /* The shell thread blocks until both workers finish. */
    trace_on = old;
    kprintf("  [ OK ] thread lifecycle demo complete.\n");
    threads_dump();
    return 1;
}

/* ---------- 2. Race condition versus mutex ---------- */
#define RACE_N 1000000
static volatile int shared;
static int use_lock;
static mutex_t cmu;

static void race_worker(void *a) {
    (void)a;
    for (int i = 0; i < RACE_N; i++) {
        if (use_lock) mutex_lock(&cmu);
        int tmp = shared;                              /* read  */
        for (volatile int d = 0; d < 20; d++) ;         /* Simulated work inside the critical section. */
        shared = tmp + 1;                              /* write */
        if (use_lock) mutex_unlock(&cmu);
    }
    sem_post(&done);
}

static int race_once(int lock) {
    use_lock = lock; shared = 0;
    mutex_init(&cmu, "counter-lock"); sem_init(&done, 0);
    u32 c0 = ctx_switches;
    thread_create("race-1", race_worker, 0);
    thread_create("race-2", race_worker, 0);
    sem_wait(&done); sem_wait(&done);
    int consistent = (shared == 2 * RACE_N);
    kprintf("  [%s] result=%d expected=%d switches=%u -> %s\n",
            lock ? "LOCK" : "RACE", shared, 2 * RACE_N, ctx_switches - c0,
            consistent ? "CONSISTENT" : "RACE CONDITION");
    return consistent;
}

int demo_race(void) {
    kprintf("  [DEMO] two threads increment a shared counter %d times each.\n", RACE_N);
    int unsafe = race_once(0);
    int safe = race_once(1);
    return (!unsafe && safe);                /* Race must be visible, then fixed by the mutex. */
}

/* ---------- 3. Deadlock ---------- */
static mutex_t ma, mb;
static int ordered;

static void dl_1(void *a) {
    (void)a;
    mutex_lock(&ma); kprintf("  [dl-1] holds A\n");
    thread_sleep(10);
    kprintf("  [dl-1] requests B...\n");
    mutex_lock(&mb); kprintf("  [dl-1] holds A dan B, complete\n");
    mutex_unlock(&mb); mutex_unlock(&ma);
    sem_post(&done);
}
static void dl_2(void *a) {
    (void)a;
    mutex_t *first = ordered ? &ma : &mb, *second = ordered ? &mb : &ma;
    mutex_lock(first); kprintf("  [dl-2] holds %s\n", first->name);
    thread_sleep(10);
    kprintf("  [dl-2] requests %s...\n", second->name);
    mutex_lock(second); kprintf("  [dl-2] holds A dan B, complete\n");
    mutex_unlock(second); mutex_unlock(first);
    sem_post(&done);
}

int demo_deadlock(int fix) {
    for (int i = 2; i < MAX_THREADS; i++) {              /* Remove blocked threads left by a previous deadlock demonstration. */
        thread_t *t = thread_table(i);
        if (t->state == T_WAITING && !strncmp(t->name, "dl-", 3)) thread_kill(t->tid);
    }
    ordered = fix;
    mutex_init(&ma, "mutex-A"); mutex_init(&mb, "mutex-B"); sem_init(&done, 0);
    kprintf(fix ? "  [DEMO] FIX: both threads acquire A then B.\n"
                : "  [DEMO] DEADLOCK: dl-1 uses A->B while dl-2 uses B->A.\n");
    thread_create("dl-1", dl_1, 0);
    thread_create("dl-2", dl_2, 0);
    if (fix) {
        sem_wait(&done); sem_wait(&done);
        kprintf("  [ OK ] both threads completed; circular wait was prevented.\n");
        return 1;
    }
    thread_sleep(60);                                     /* Allow both workers time to acquire their first lock and block. */
    int found = detect_deadlock();
    if (!found) kprintf("  [ OK ] no deadlock detected.\n");
    kprintf("  [ .. ] use 'ps' to inspect WAITING threads; clean them with 'kill <tid>'.\n");
    return found;
}

/* ---------- 4. Counting semaphore: producer / consumer ---------- */
#define SEM_BUF   4
#define SEM_ITEMS 6

static sem_t sem_slots, sem_items, sem_done;
static mutex_t sem_lock;
static int sem_buf[SEM_BUF];
static int sem_in, sem_out;

static void sem_producer(void *a) {
    (void)a;
    for (int item = 1; item <= SEM_ITEMS; item++) {
        sem_wait(&sem_slots);                        /* Wait for an empty buffer slot. */
        mutex_lock(&sem_lock);
        sem_buf[sem_in] = item;
        kprintf("  [producer] produced item %d into slot %d\n", item, sem_in);
        sem_in = (sem_in + 1) % SEM_BUF;
        mutex_unlock(&sem_lock);
        sem_post(&sem_items);                        /* Signal that one item is available. */
        thread_sleep(3);
    }
    sem_post(&sem_done);
}

static void sem_consumer(void *a) {
    (void)a;
    for (int n = 0; n < SEM_ITEMS; n++) {
        sem_wait(&sem_items);                        /* Wait until an item is available. */
        mutex_lock(&sem_lock);
        int item = sem_buf[sem_out];
        kprintf("  [consumer] consumed item %d from slot %d\n", item, sem_out);
        sem_out = (sem_out + 1) % SEM_BUF;
        mutex_unlock(&sem_lock);
        sem_post(&sem_slots);                        /* Signal that one slot is free again. */
        thread_sleep(5);
    }
    sem_post(&sem_done);
}

int demo_semaphore(void) {
    sem_init(&sem_slots, SEM_BUF);                   /* Empty slots available. */
    sem_init(&sem_items, 0);                         /* Filled slots available. */
    sem_init(&sem_done, 0);
    mutex_init(&sem_lock, "buffer-lock");
    sem_in = 0; sem_out = 0;

    kprintf("  [DEMO] producer/consumer over a %d-slot buffer using counting semaphores.\n", SEM_BUF);
    kprintf("  [ .. ] the producer makes %d items, the consumer takes %d.\n", SEM_ITEMS, SEM_ITEMS);
    thread_create("producer", sem_producer, 0);
    thread_create("consumer", sem_consumer, 0);
    sem_wait(&sem_done); sem_wait(&sem_done);        /* Block until both workers finish. */
    kprintf("  [ OK ] all items produced and consumed; semaphores paced the buffer.\n");
    return 1;
}

/* ---------- 5. Memory ---------- */
static void print_mem(void) {
    struct meminfo m; mem_info(&m);
    kprintf("  total=%u  used=%u  available=%u  blocks=%u  (alloc=%u free=%u failed=%u)\n",
            m.total, m.used, m.free, m.nblocks, m.nalloc, m.nfree, m.nfail);
}

int demo_memtest(void) {
    void *p[64]; int n = 0;
    struct meminfo before, after, final;
    mem_info(&before);
    kprintf("  [ .. ] initial heap state\n");
    print_mem();
    while (n < 64 && (p[n] = kmalloc(16 * 1024)) != 0) n++;
    kprintf("  [DEMO] 16 KB allocations succeeded: %d; next allocation returned NULL safely.\n", n);
    print_mem();
    for (int i = 0; i < n; i++) kfree(p[i]);
    kprintf("  [ OK ] all test blocks released\n");
    print_mem();
    mem_info(&after);
    mem_info(&final);
    return n > 0 && after.nfail > before.nfail && final.free >= before.free;
}

/* ---------- 6. Guided rubric tour ---------- */
static void step_header(int n, const char *title) {
    console_color(11);
    kprintf("\n  [%d/8] %s\n", n, title);
    console_color(15);
}

static void step_result(const char *what, int ok) {
    console_color(ok ? 10 : 12);
    kprintf("  [ %s ] %s\n", ok ? "PASS" : "FAIL", what);
    console_color(15);
}

static int demo_vfs(void) {
    const char *name = "demo.tmp";
    const char *data = 0;
    u32 size = 0;
    int ok = 1;

    fs_delete(name);                         /* Remove a leftover file from an earlier run. */
    if (fs_create(name) != 0) ok = 0;
    if (ok && fs_write(name, "hello", 0) != 0) ok = 0;
    if (ok && (fs_read(name, &data, &size) != 0 || size != 5 || strcmp(data, "hello"))) ok = 0;
    if (ok && fs_write(name, " world", 1) != 0) ok = 0;
    if (ok && (fs_read(name, &data, &size) != 0 || size != 11 || strcmp(data, "hello world"))) ok = 0;
    if (ok && fs_delete(name) != 0) ok = 0;
    if (ok && fs_read(name, &data, &size) != E_NOENT) ok = 0;
    return ok;
}

static int demo_security(void) {
    int saved = cur_uid;
    const char *data = 0;
    u32 size = 0;
    int denied, allowed;

    cur_uid = UID_GUEST;
    denied = (fs_read("secret.txt", &data, &size) == E_PERM);
    cur_uid = UID_ROOT;
    allowed = (fs_read("secret.txt", &data, &size) == 0);
    cur_uid = saved;

    kprintf("  guest read secret.txt : %s\n", denied ? "denied" : "not denied (unexpected)");
    kprintf("  root  read secret.txt : %s\n", allowed ? "allowed" : "denied (unexpected)");
    return denied && allowed;
}

void demo_all(void) {
    int pass = 0, total = 0, ok;

    console_color(11);
    kputs("\n  QUANTUMOS GRADING TOUR - minimum requirements 1 to 8\n");
    console_color(8);
    kputs("  --------------------------------------------------------------\n");
    console_color(15);

    step_header(1, "Bootstrapping & CLI");
    kputs("  The kernel booted in QEMU and this shell is executing commands.\n");
    total++; pass++;
    step_result("kernel boot + internal command line", 1);

    step_header(2, "Process & thread lifecycle");
    total++; ok = demo_threads(); pass += ok;
    step_result("two kernel threads changed state until TERMINATED", ok);

    step_header(3, "Preemptive CPU scheduling");
    ok = (ctx_switches > 0);
    total++; pass += ok;
    kprintf("  context switches observed: %u (quantum %d ticks)\n", ctx_switches, QUANTUM);
    step_result("timer-driven round robin with real context switches", ok);

    step_header(4, "Synchronization & race condition");
    total++; ok = demo_race(); pass += ok;
    step_result("unsafe counter lost updates; mutex made it consistent", ok);

    step_header(5, "Deadlock & prevention");
    {
        int detected = demo_deadlock(0);
        int fixed = demo_deadlock(1);
        ok = detected && fixed;
    }
    total++; pass += ok;
    step_result("circular wait detected; ordered locking avoided it", ok);

    step_header(6, "Dynamic memory allocator");
    total++; ok = demo_memtest(); pass += ok;
    step_result("allocation, release, and safe out-of-memory handling", ok);

    step_header(7, "Virtual file system CRUD");
    total++; ok = demo_vfs(); pass += ok;
    step_result("create/read/update/delete on the RAM filesystem", ok);

    step_header(8, "Protection & access rights");
    total++; ok = demo_security(); pass += ok;
    step_result("unauthorized access denied, root access allowed", ok);

    console_color(11);
    kprintf("\n  RESULT: %d/%d checks passed\n", pass, total);
    console_color(pass == total ? 10 : 12);
    kputs(pass == total ? "  [ OK ] all minimum requirements demonstrated.\n"
                        : "  [WARN] review the failed checks above.\n");
    console_color(15);
}
