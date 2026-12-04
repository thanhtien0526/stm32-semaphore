#include "port.h"
#include "sched.h"
#include "sem.h"
#include <assert.h>
#include <stdio.h>

/* Khai bao ham gia lap tu port_stub.c */
extern void stub_reset(void);
extern void stub_tick_advance(uint32_t ms);
extern void stub_trigger_timer_isr(void);

static sem_t        g_sem;
static sem_t        g_done_sem;
static sem_t        g_sync_sem;
static sem_t        g_mtx;
static sem_t        g_cnt_sem;

static uint8_t      g_order[3];
static uint8_t      g_order_idx;
static uint32_t     g_timeouts[3];
static sem_status_t g_results[3];
static sem_status_t g_last_isr_st;

/* ---------- TEST 1: Hang cho WAIT_FIFO va WAIT_PRIO ---------- */
static void task_order_worker(task_t *self) {
    if (self->step == 0u) {
        sem_status_t st = sem_acquire(&g_sem, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        self->step = 1u;
    }
    if (self->step == 1u) {
        if (self->wait_res == SEM_OK && g_order_idx < 3u) {
            g_order[g_order_idx++] = self->id;
        }
        self->step = 2u;
        sem_acquire(&g_done_sem, SEM_WAIT_FOREVER);
    }
}

static void run_order_case(sem_order_t order, uint8_t e0, uint8_t e1, uint8_t e2) {
    task_t t1, t2, t3;
    sched_init();
    stub_reset();
    g_order_idx = 0u;

    assert(sem_create(&g_done_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);
    assert(sem_create(&g_sem, SEM_BINARY, 0u, 1u, order) == SEM_OK);

    /* Them tung task de chung block theo dung thu tu: T1(prio 3) -> T2(prio 1) -> T3(prio 2) */
    sched_add_task(&t1, 1u, 3u, task_order_worker);
    sched_run_once();
    sched_add_task(&t2, 2u, 1u, task_order_worker);
    sched_run_once();
    sched_add_task(&t3, 3u, 2u, task_order_worker);
    sched_run_once();

    sem_show_blocked(&g_sem);

    for (int i = 0; i < 3; i++) {
        assert(sem_release(&g_sem) == SEM_OK);
        sched_run_once();
    }

    assert(g_order[0] == e0 && g_order[1] == e1 && g_order[2] == e2);
}

static void test_fifo_and_prio(void) {
    run_order_case(WAIT_FIFO, 1u, 2u, 3u);
    run_order_case(WAIT_PRIO, 2u, 3u, 1u);
    printf("[PASS] Test 1: WAIT_FIFO (1->2->3) & WAIT_PRIO (2->3->1)\n");
}

/* ---------- TEST 2: Timeout go dung task o giua hang cho ---------- */
static void task_timeout_worker(task_t *self) {
    if (self->step == 0u) {
        sem_status_t st = sem_acquire(&g_sem, g_timeouts[self->id - 1u]);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        self->step = 1u;
    }
    if (self->step == 1u) {
        g_results[self->id - 1u] = self->wait_res;
        self->step = 2u;
        sem_acquire(&g_done_sem, SEM_WAIT_FOREVER);
    }
}

static void test_timeout_middle(void) {
    task_t t1, t2, t3;
    sem_info_t info;
    sched_init();
    stub_reset();

    g_timeouts[0] = 50u;
    g_timeouts[1] = 10u; /* Task giua het han truoc */
    g_timeouts[2] = 50u;

    assert(sem_create(&g_done_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);
    assert(sem_create(&g_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);

    sched_add_task(&t1, 1u, 1u, task_timeout_worker);
    sched_run_once();
    sched_add_task(&t2, 2u, 1u, task_timeout_worker);
    sched_run_once();
    sched_add_task(&t3, 3u, 1u, task_timeout_worker);
    sched_run_once();

    stub_tick_advance(15u);
    sched_run_once(); /* T2 phai timeout va duoc go khoi giua wait_head */

    assert(g_results[1] == SEM_TIMEOUT);
    assert(sem_info(&g_sem, &info) == SEM_OK && info.waiting_count == 2u);

    /* Danh thuc 2 task con lai de chac chan danh sach lien ket khong bi dut */
    assert(sem_release(&g_sem) == SEM_OK);
    sched_run_once();
    assert(sem_release(&g_sem) == SEM_OK);
    sched_run_once();

    assert(g_results[0] == SEM_OK && g_results[2] == SEM_OK);
    printf("[PASS] Test 2: Timeout giua hang cho & giu nguyen lien ket\n");
}

/* ---------- TEST 3: Mutex ownership, khoa de quy & chan ISR ---------- */
static sem_status_t g_b_rel_err;
static sem_status_t g_b_nowait_err;
static sem_status_t g_b_unlock_ok;
static uint8_t      g_b_got_mtx;

static void task_mutex_a(task_t *self) {
    sem_info_t info;
    if (self->step == 0u) {
        assert(sem_acquire(&g_mtx, SEM_NO_WAIT) == SEM_OK);
        assert(sem_acquire(&g_mtx, SEM_NO_WAIT) == SEM_OK); /* Khoa de quy lan 2 */
        assert(sem_info(&g_mtx, &info) == SEM_OK && info.lock_count == 2u);
        self->step = 1u;
        sem_acquire(&g_sync_sem, SEM_WAIT_FOREVER);
        return;
    }
    if (self->step == 1u) {
        /* Mo khoa lan 1 -> lock_count con 1, van thuoc TA */
        assert(sem_release(&g_mtx) == SEM_OK);
        assert(sem_info(&g_mtx, &info) == SEM_OK && info.lock_count == 1u && info.owner_id == 1u);
        /* Mo khoa lan 2 -> chuyen thang quyen so huu cho TB dang cho */
        assert(sem_release(&g_mtx) == SEM_OK);
        self->step = 2u;
        sem_acquire(&g_done_sem, SEM_WAIT_FOREVER);
    }
}

static void task_mutex_b(task_t *self) {
    if (self->step == 0u) {
        g_b_rel_err    = sem_release(&g_mtx);           /* Sai owner */
        g_b_nowait_err = sem_acquire(&g_mtx, SEM_NO_WAIT);
        sem_release(&g_sync_sem);                       /* Danh thuc TA de TA mo khoa */
        self->step = 1u;
        sem_acquire(&g_mtx, SEM_WAIT_FOREVER);
        return;
    }
    if (self->step == 1u) {
        g_b_got_mtx   = (self->wait_res == SEM_OK) ? 1u : 0u;
        g_b_unlock_ok = sem_release(&g_mtx);
        self->step = 2u;
        sem_acquire(&g_done_sem, SEM_WAIT_FOREVER);
    }
}

static void test_mutex_recursive_owner(void) {
    task_t ta, tb;
    sem_info_t info;
    sched_init();
    stub_reset();
    g_b_got_mtx = 0u;

    assert(sem_create(&g_done_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);
    assert(sem_create(&g_sync_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);
    assert(sem_create(&g_mtx, SEM_MUTEX, 1u, 1u, WAIT_FIFO) == SEM_OK);

    sched_add_task(&ta, 1u, 1u, task_mutex_a);
    sched_run_once(); /* TA lock 2 lan roi cho sync */

    assert(sem_release_from_isr(&g_mtx) == SEM_ERR_OWNER); /* ISR khong duoc unlock mutex */

    sched_add_task(&tb, 2u, 2u, task_mutex_b);
    sched_run_once(); /* TB thu release nham -> bao loi -> danh thuc TA -> block cho mutex */
    sched_run_once(); /* TA mo khoa 2 lan -> chuyen quyen cho TB */
    sched_run_once(); /* TB nhan mutex va mo khoa sach */

    assert(g_b_rel_err == SEM_ERR_OWNER);
    assert(g_b_nowait_err == SEM_TIMEOUT);
    assert(g_b_got_mtx == 1u && g_b_unlock_ok == SEM_OK);
    assert(sem_info(&g_mtx, &info) == SEM_OK && info.count == 1u && info.owner_id == 0u);
    printf("[PASS] Test 3: Mutex ownership, recursive lock & chan ISR unlock\n");
}

/* ---------- TEST 4: sem_flush() va sem_delete() ---------- */
static void task_wait_forever_worker(task_t *self) {
    if (self->step == 0u) {
        sem_status_t st = sem_acquire(&g_sem, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        self->step = 1u;
    }
    if (self->step == 1u) {
        g_results[self->id - 1u] = self->wait_res;
        self->step = 2u;
        sem_acquire(&g_done_sem, SEM_WAIT_FOREVER);
    }
}

static void test_flush_and_delete(void) {
    task_t t1, t2, t3;

    /* 4a. Flush danh thuc ca 3 task voi ma SEM_FLUSHED */
    sched_init();
    stub_reset();
    assert(sem_create(&g_done_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);
    assert(sem_create(&g_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);

    sched_add_task(&t1, 1u, 1u, task_wait_forever_worker);
    sched_add_task(&t2, 2u, 1u, task_wait_forever_worker);
    sched_add_task(&t3, 3u, 1u, task_wait_forever_worker);
    sched_run_once();
    sched_run_once();
    sched_run_once();

    assert(sem_flush(&g_sem) == SEM_OK);
    sched_run_once();
    sched_run_once();
    sched_run_once();
    assert(g_results[0] == SEM_FLUSHED && g_results[1] == SEM_FLUSHED && g_results[2] == SEM_FLUSHED);

    /* 4b. Delete danh thuc task voi ma SEM_ERR_DELETED */
    sched_init();
    stub_reset();
    assert(sem_create(&g_done_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);
    assert(sem_create(&g_sem, SEM_BINARY, 0u, 1u, WAIT_FIFO) == SEM_OK);

    sched_add_task(&t1, 1u, 1u, task_wait_forever_worker);
    sched_add_task(&t2, 2u, 1u, task_wait_forever_worker);
    sched_run_once();
    sched_run_once();

    assert(sem_delete(&g_sem) == SEM_OK);
    sched_run_once();
    sched_run_once();
    assert(g_results[0] == SEM_ERR_DELETED && g_results[1] == SEM_ERR_DELETED);
    assert(sem_acquire(&g_sem, SEM_NO_WAIT) == SEM_ERR_DELETED);
    printf("[PASS] Test 4: sem_flush() & sem_delete()\n");
}

/* ---------- TEST 5: Counting burst tu ISR (co gioi han max_count) ---------- */
static void isr_timer_sim(void) {
    g_last_isr_st = sem_release_from_isr(&g_cnt_sem);
}

static void test_counting_burst(void) {
    sem_info_t info;
    sched_init();
    stub_reset();

    assert(sem_create(&g_cnt_sem, SEM_COUNTING, 0u, 3u, WAIT_FIFO) == SEM_OK);
    port_register_timer_cb(isr_timer_sim);

    /* 3 ngat dau tich luy du 3 token, ngat thu 4 bao SEM_ERR_FULL */
    for (int i = 0; i < 3; i++) {
        stub_trigger_timer_isr();
        assert(g_last_isr_st == SEM_OK);
    }
    stub_trigger_timer_isr();
    assert(g_last_isr_st == SEM_ERR_FULL);

    assert(sem_info(&g_cnt_sem, &info) == SEM_OK && info.count == 3u);
    assert(sem_acquire(&g_cnt_sem, SEM_NO_WAIT) == SEM_OK);
    assert(sem_acquire(&g_cnt_sem, SEM_NO_WAIT) == SEM_OK);
    assert(sem_acquire(&g_cnt_sem, SEM_NO_WAIT) == SEM_OK);
    assert(sem_acquire(&g_cnt_sem, SEM_NO_WAIT) == SEM_TIMEOUT);
    printf("[PASS] Test 5: Counting burst tu ISR (max_count = 3)\n");
}

int main(void) {
    test_fifo_and_prio();
    test_timeout_middle();
    test_mutex_recursive_owner();
    test_flush_and_delete();
    test_counting_burst();
    printf("\n==> TAT CA 5/5 UNIT TEST DEU PASS!\n");
    return 0;
}