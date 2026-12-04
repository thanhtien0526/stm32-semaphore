#include "app.h"
#include "port.h"
#include "sched.h"
#include "sem.h"
#include <stdio.h>
#include <string.h>

static sem_t  g_sem_a;
static sem_t  g_sem_done;
static task_t g_tasks[4];

static void uart_puts(const char *s) {
    if (s != NULL) {
        port_uart_send((const uint8_t *)s, (uint16_t)strlen(s));
    }
}

/* =========================================================================
 * T1: Wait-and-signal (ISR nut nhan -> Task, do do tre bang DWT->CYCCNT)
 * ========================================================================= */
static volatile uint32_t g_t1_isr_cyc = 0u;
static uint32_t          g_t1_count   = 0u;

static void t1_btn_isr(void) {
    g_t1_isr_cyc = port_cycles_get();
    (void)sem_release_from_isr(&g_sem_a);
}

static void t1_worker(task_t *self) {
    sem_status_t st;
    switch (self->step) {
    case 0u:
        st = sem_acquire(&g_sem_a, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        /* fall through */
    case 1u:
        if (self->wait_res == SEM_OK) {
            uint32_t lat = port_cycles_get() - g_t1_isr_cyc;
            g_t1_count++;
            port_led_toggle(PORT_LED_0);
            char buf[80];
            int n = snprintf(buf, sizeof(buf),
                             "[T1] Press #%lu | ISR->Task latency = %lu cycles\r\n",
                             (unsigned long)g_t1_count, (unsigned long)lat);
            if (n > 0) {
                port_uart_send((const uint8_t *)buf, (uint16_t)n);
            }
        }
        self->step = 0u;
        break;
    default:
        self->step = 0u;
        break;
    }
}

void app_demo_t1_init(void) {
    sched_init();
    g_t1_count = 0u;
    (void)sem_create(&g_sem_a, SEM_BINARY, 0u, 1u, WAIT_FIFO);
    (void)sched_add_task(&g_tasks[0], 1u, 1u, t1_worker);
    port_register_btn_cb(PORT_BTN_START, t1_btn_isr);
    uart_puts("[T1] Ready: nhan nut PA0 (START) de kich hoat task...\r\n");
}

/* =========================================================================
 * T2: Multiple-task wait-and-signal + sem_flush()
 * ========================================================================= */
static uint32_t g_t2_start_tick = 0u;

static void t2_waiter(task_t *self) {
    sem_status_t st;
    char buf[72];

    switch (self->step) {
    case 0u:
        snprintf(buf, sizeof(buf), "[T2] Task %u: dang cho sem_flush...\r\n", self->id);
        uart_puts(buf);
        st = sem_acquire(&g_sem_a, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        /* fall through */
    case 1u:
        port_led_toggle((port_led_t)(self->id - 1u));
        snprintf(buf, sizeof(buf), "[T2] Task %u: tinh day! res=%d (FLUSHED=%d)\r\n",
                 self->id, (int)self->wait_res, (int)SEM_FLUSHED);
        uart_puts(buf);
        self->step = 2u;
        (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
        break;
    default:
        break;
    }
}

static void t2_flusher(task_t *self) {
    if (self->step == 0u) {
        /* Cho 500ms de ca 3 task vao trang thai BLOCKED roi moi flush */
        if ((port_tick_get() - g_t2_start_tick) >= 500u) {
            sem_show_blocked(&g_sem_a);
            uart_puts("[T2] Task 4: goi sem_flush() danh thuc ca 3 task!\r\n");
            (void)sem_flush(&g_sem_a);
            self->step = 1u;
            (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
        }
    }
}

void app_demo_t2_init(void) {
    sched_init();
    g_t2_start_tick = port_tick_get();
    (void)sem_create(&g_sem_a,    SEM_BINARY, 0u, 1u, WAIT_FIFO);
    (void)sem_create(&g_sem_done, SEM_BINARY, 0u, 1u, WAIT_FIFO);
    (void)sched_add_task(&g_tasks[0], 1u, 1u, t2_waiter);
    (void)sched_add_task(&g_tasks[1], 2u, 1u, t2_waiter);
    (void)sched_add_task(&g_tasks[2], 3u, 1u, t2_waiter);
    (void)sched_add_task(&g_tasks[3], 4u, 2u, t2_flusher);
    uart_puts("[T2] Start: 3 task cho tren binary sem, Task 4 se flush sau 500ms\r\n");
}

/* =========================================================================
 * T3: Credit-tracking (Counting vs Binary khi ngat timer ban nhanh)
 * ========================================================================= */
static volatile uint32_t g_t3_isr_cnt  = 0u;
static uint32_t          g_t3_proc_cnt = 0u;
static uint8_t           g_t3_counting = 1u;

static void t3_timer_isr(void) {
    g_t3_isr_cnt++;
    (void)sem_release_from_isr(&g_sem_a);
}

static void t3_consumer(task_t *self) {
    sem_status_t st;
    switch (self->step) {
    case 0u:
        st = sem_acquire(&g_sem_a, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        /* fall through */
    case 1u:
        if (self->wait_res == SEM_OK) {
            /* Mo phong xu ly cham hon toc do ngat */
            for (volatile uint32_t d = 0u; d < 20000u; d++) {}
            g_t3_proc_cnt++;
            if ((g_t3_proc_cnt % 10u) == 0u) {
                uint32_t isr_now = g_t3_isr_cnt;
                uint32_t lost    = (isr_now > g_t3_proc_cnt) ? (isr_now - g_t3_proc_cnt) : 0u;
                char buf[88];
                int n = snprintf(buf, sizeof(buf),
                                 "[T3-%s] isr=%lu proc=%lu lost=%lu\r\n",
                                 g_t3_counting ? "CNT" : "BIN",
                                 (unsigned long)isr_now,
                                 (unsigned long)g_t3_proc_cnt,
                                 (unsigned long)lost);
                if (n > 0) {
                    port_uart_send((const uint8_t *)buf, (uint16_t)n);
                }
                port_led_toggle(PORT_LED_1);
            }
        }
        self->step = 0u;
        break;
    default:
        self->step = 0u;
        break;
    }
}

void app_demo_t3_init(uint32_t burst_period_us, uint8_t use_counting) {
    sched_init();
    g_t3_isr_cnt  = 0u;
    g_t3_proc_cnt = 0u;
    g_t3_counting = use_counting;

    if (use_counting) {
        (void)sem_create(&g_sem_a, SEM_COUNTING, 0u, 100u, WAIT_FIFO);
    } else {
        (void)sem_create(&g_sem_a, SEM_BINARY, 0u, 1u, WAIT_FIFO);
    }
    (void)sched_add_task(&g_tasks[0], 1u, 1u, t3_consumer);
    port_register_timer_cb(t3_timer_isr);
    port_sample_timer_start(burst_period_us);
    uart_puts(use_counting ? "[T3] Mode: COUNTING semaphore\r\n"
                           : "[T3] Mode: BINARY semaphore\r\n");
}

/* =========================================================================
 * T4: Single shared resource (Binary vs Mutex + mo phong release nham)
 * ========================================================================= */
static uint8_t g_t4_a_holding = 0u;

static void t4_task_a(task_t *self) {
    if (self->step == 0u) {
        if (sem_acquire(&g_sem_a, SEM_NO_WAIT) == SEM_OK) {
            g_t4_a_holding = 1u;
            uart_puts("[T4] TaskA: BAT DAU ghi UART... ");
            /* Nhuong CPU khi van dang giu khoa de TaskB thu release nham */
            self->step = 1u;
            return;
        }
    } else if (self->step == 1u) {
        uart_puts("TaskA: KET THUC ghi UART.\r\n");
        g_t4_a_holding = 0u;
        (void)sem_release(&g_sem_a);
        self->step = 2u;
        (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
    }
}

static void t4_task_b(task_t *self) {
    if (self->step == 0u) {
        if (!g_t4_a_holding) {
            return; /* Doi TaskA giu khoa truoc */
        }
        /* Co tinh goi release khi khong phai chu so huu */
        sem_status_t rel_st = sem_release(&g_sem_a);
        if (rel_st == SEM_OK) {
            /* Binary cho phep release nham -> TaskB xen ngang lam hong chuoi UART */
            (void)sem_acquire(&g_sem_a, SEM_NO_WAIT);
            uart_puts("<<TaskB XEN NGANG DO RELEASE NHAM!>> ");
            (void)sem_release(&g_sem_a);
            self->step = 2u;
            (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
        } else {
            /* Mutex tu choi vi sai owner -> TaskB phai block cho TaskA xong */
            self->step = 1u;
            if (sem_acquire(&g_sem_a, SEM_WAIT_FOREVER) == SEM_WOULD_BLOCK) {
                return;
            }
        }
    } else if (self->step == 1u) {
        uart_puts("[T4] TaskB: bi tu choi release nham (SEM_ERR_OWNER), da doi TaskA xong moi in!\r\n");
        (void)sem_release(&g_sem_a);
        self->step = 2u;
        (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
    }
}

void app_demo_t4_init(uint8_t use_mutex) {
    sched_init();
    g_t4_a_holding = 0u;
    (void)sem_create(&g_sem_done, SEM_BINARY, 0u, 1u, WAIT_FIFO);
    if (use_mutex) {
        (void)sem_create(&g_sem_a, SEM_MUTEX, 1u, 1u, WAIT_FIFO);
        uart_puts("[T4] Mode: MUTEX (co kiem tra ownership)\r\n");
    } else {
        (void)sem_create(&g_sem_a, SEM_BINARY, 1u, 1u, WAIT_FIFO);
        uart_puts("[T4] Mode: BINARY (khong co ownership)\r\n");
    }
    /* Cung uu tien de xoay vong round-robin giua TaskA va TaskB */
    (void)sched_add_task(&g_tasks[0], 1u, 1u, t4_task_a);
    (void)sched_add_task(&g_tasks[1], 2u, 1u, t4_task_b);
}

/* =========================================================================
 * T5: Recursive Mutex (Task -> FuncA -> FuncB cung lock) vs Binary deadlock
 * ========================================================================= */
static void t5_func_b(void) {
    sem_info_t info;
    sem_status_t st = sem_acquire(&g_sem_a, SEM_NO_WAIT);
    if (st != SEM_OK) {
        uart_puts("[T5] FuncB: khong lock duoc -> TU DEADLOCK!\r\n");
        return;
    }
    (void)sem_info(&g_sem_a, &info);
    char buf[64];
    snprintf(buf, sizeof(buf), "[T5] FuncB: lock OK (lock_count=%u)\r\n", info.lock_count);
    uart_puts(buf);
    (void)sem_release(&g_sem_a);
}

static void t5_func_a(void) {
    sem_info_t info;
    sem_status_t st = sem_acquire(&g_sem_a, SEM_NO_WAIT);
    if (st != SEM_OK) {
        uart_puts("[T5] FuncA: khong lock duoc -> TU DEADLOCK tren binary sem!\r\n");
        return;
    }
    (void)sem_info(&g_sem_a, &info);
    char buf[64];
    snprintf(buf, sizeof(buf), "[T5] FuncA: lock OK (lock_count=%u)\r\n", info.lock_count);
    uart_puts(buf);
    t5_func_b();
    (void)sem_release(&g_sem_a);
}

static void t5_task_entry(task_t *self) {
    if (self->step == 0u) {
        sem_info_t info;
        if (sem_acquire(&g_sem_a, SEM_NO_WAIT) == SEM_OK) {
            (void)sem_info(&g_sem_a, &info);
            char buf[64];
            snprintf(buf, sizeof(buf), "[T5] Task : lock OK (lock_count=%u)\r\n", info.lock_count);
            uart_puts(buf);
            t5_func_a();
            (void)sem_release(&g_sem_a);
            (void)sem_info(&g_sem_a, &info);
            snprintf(buf, sizeof(buf), "[T5] Done : final count=%u, lock_count=%u\r\n",
                     info.count, info.lock_count);
            uart_puts(buf);
        }
        self->step = 1u;
        (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
    }
}

void app_demo_t5_init(uint8_t use_mutex) {
    sched_init();
    (void)sem_create(&g_sem_done, SEM_BINARY, 0u, 1u, WAIT_FIFO);
    if (use_mutex) {
        (void)sem_create(&g_sem_a, SEM_MUTEX, 1u, 1u, WAIT_FIFO);
        uart_puts("[T5] Mode: RECURSIVE MUTEX\r\n");
    } else {
        (void)sem_create(&g_sem_a, SEM_BINARY, 1u, 1u, WAIT_FIFO);
        uart_puts("[T5] Mode: BINARY (kiem tra tu deadlock)\r\n");
    }
    (void)sched_add_task(&g_tasks[0], 1u, 1u, t5_task_entry);
}

/* =========================================================================
 * T6: Multiple equivalent resources (3 task dung chung 2 tai nguyen)
 * ========================================================================= */
static void t6_worker(task_t *self) {
    sem_status_t st;
    sem_info_t   info;
    char         buf[80];

    switch (self->step) {
    case 0u:
        st = sem_acquire(&g_sem_a, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            snprintf(buf, sizeof(buf), "[T6] Task %u: HET tai nguyen -> BLOCKED\r\n", self->id);
            uart_puts(buf);
            self->step = 1u;
            return;
        }
        (void)sem_info(&g_sem_a, &info);
        snprintf(buf, sizeof(buf), "[T6] Task %u: LAY duoc tai nguyen (con lai=%u)\r\n",
                 self->id, info.count);
        uart_puts(buf);
        port_led_set((port_led_t)(self->id - 1u), 1u);
        /* Nhuong CPU 1 luot de 2 task kia chay va Task thu 3 bi block */
        self->step = 2u;
        return;

    case 1u: /* Duoc danh thuc sau khi 1 task khac tra tai nguyen */
        snprintf(buf, sizeof(buf), "[T6] Task %u: tinh day va LAY duoc tai nguyen!\r\n", self->id);
        uart_puts(buf);
        port_led_set((port_led_t)(self->id - 1u), 1u);
        self->step = 2u;
        return;

    case 2u:
        snprintf(buf, sizeof(buf), "[T6] Task %u: TRA lai tai nguyen\r\n", self->id);
        uart_puts(buf);
        port_led_set((port_led_t)(self->id - 1u), 0u);
        (void)sem_release(&g_sem_a);
        self->step = 3u;
        (void)sem_acquire(&g_sem_done, SEM_WAIT_FOREVER);
        break;

    default:
        break;
    }
}

void app_demo_t6_init(void) {
    sched_init();
    (void)sem_create(&g_sem_a,    SEM_COUNTING, 2u, 2u, WAIT_FIFO);
    (void)sem_create(&g_sem_done, SEM_BINARY,   0u, 1u, WAIT_FIFO);
    (void)sched_add_task(&g_tasks[0], 1u, 1u, t6_worker);
    (void)sched_add_task(&g_tasks[1], 2u, 1u, t6_worker);
    (void)sched_add_task(&g_tasks[2], 3u, 1u, t6_worker);
    uart_puts("[T6] Start: 3 task chia se 2 tai nguyen (counting init=2)\r\n");
}

/* =========================================================================
 * BENCHMARK: Do chi phi acquire/release bang DWT->CYCCNT (lap >= 1000 lan)
 * ========================================================================= */
static uint32_t g_bench_iters = 1000u;

static void bench_one_type(const char *label, sem_type_t type) {
    sem_t bsem;
    (void)sem_create(&bsem, type, 1u, 1u, WAIT_FIFO);

    uint32_t acq_min = 0xFFFFFFFFu, acq_max = 0u, acq_sum = 0u;
    uint32_t rel_min = 0xFFFFFFFFu, rel_max = 0u, rel_sum = 0u;

    for (uint32_t i = 0u; i < g_bench_iters; i++) {
        uint32_t t0 = port_cycles_get();
        (void)sem_acquire(&bsem, SEM_NO_WAIT);
        uint32_t dt_acq = port_cycles_get() - t0;

        uint32_t t1 = port_cycles_get();
        (void)sem_release(&bsem);
        uint32_t dt_rel = port_cycles_get() - t1;

        if (dt_acq < acq_min) acq_min = dt_acq;
        if (dt_acq > acq_max) acq_max = dt_acq;
        acq_sum += dt_acq;

        if (dt_rel < rel_min) rel_min = dt_rel;
        if (dt_rel > rel_max) rel_max = dt_rel;
        rel_sum += dt_rel;
    }

    char buf[120];
    int n = snprintf(buf, sizeof(buf),
                     "[BENCH-%s x%lu] acq(min/avg/max)=%lu/%lu/%lu | rel(min/avg/max)=%lu/%lu/%lu cyc\r\n",
                     label, (unsigned long)g_bench_iters,
                     (unsigned long)acq_min, (unsigned long)(acq_sum / g_bench_iters), (unsigned long)acq_max,
                     (unsigned long)rel_min, (unsigned long)(rel_sum / g_bench_iters), (unsigned long)rel_max);
    if (n > 0) {
        port_uart_send((const uint8_t *)buf, (uint16_t)n);
    }
}

static void bench_task_entry(task_t *self) {
    (void)self;
    bench_one_type("BIN", SEM_BINARY);
    bench_one_type("CNT", SEM_COUNTING);
    bench_one_type("MTX", SEM_MUTEX);
}

void app_bench_sem_cycles(uint32_t iterations) {
    sched_init();
    g_bench_iters = (iterations > 0u) ? iterations : 1000u;
    (void)sched_add_task(&g_tasks[0], 99u, 0u, bench_task_entry);
    sched_run_once();
}