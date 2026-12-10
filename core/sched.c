#include "sched.h"
#include "port.h"
#include <stddef.h>

static task_t  *g_tasks[SCHED_MAX_TASKS];
static uint8_t  g_task_count = 0u;
static uint8_t  g_rr_cursor  = 0u;
static task_t  *g_current    = NULL;

static uint64_t g_idle_cycles  = 0u;
static uint64_t g_total_cycles = 0u;

void sched_init(void) {
    uint32_t pm = port_enter_critical();
    g_task_count   = 0u;
    g_rr_cursor    = 0u;
    g_current      = NULL;
    g_idle_cycles  = 0u;
    g_total_cycles = 0u;
    port_exit_critical(pm);
}

int sched_add_task(task_t *task, uint8_t id, uint8_t priority, task_entry_t entry) {
    if (task == NULL || entry == NULL) {
        return -1;
    }

    uint32_t pm = port_enter_critical();
    if (g_task_count >= SCHED_MAX_TASKS) {
        port_exit_critical(pm);
        return -1;
    }

    task->id          = id;
    task->priority    = priority;
    task->state       = TASK_READY;
    task->step        = 0u;
    task->has_timeout = 0u;
    task->wake_tick   = 0u;
    task->wait_res    = SEM_OK;
    task->wait_sem    = NULL;
    task->next_wait   = NULL;
    task->entry       = entry;

    g_tasks[g_task_count++] = task;
    port_exit_critical(pm);
    return 0;
}

task_t *sched_current_task(void) {
    return g_current;
}

void sched_run_once(void) {
    uint32_t t_start = port_cycles_get();

    /* 1. Kiem tra cac task dang block co timeout */
    for (uint8_t i = 0u; i < g_task_count; i++) {
        task_t *t = g_tasks[i];
        if (t->state == TASK_BLOCKED && t->has_timeout) {
            sem_timeout_remove(t);
        }
    }

    /* 2. Chon task READY co uu tien cao nhat (priority nho nhat), xoay vong neu bang nhau */
    uint32_t pm = port_enter_critical();
    task_t *best = NULL;
    uint8_t best_idx = 0u;

    for (uint8_t offset = 0u; offset < g_task_count; offset++) {
        uint8_t idx = (uint8_t)((g_rr_cursor + offset) % g_task_count);
        task_t *t = g_tasks[idx];
        if (t->state == TASK_READY) {
            if (best == NULL || t->priority < best->priority) {
                best = t;
                best_idx = idx;
            }
        }
    }

    if (best != NULL) {
        best->state = TASK_RUNNING;
        g_current   = best;
        g_rr_cursor = (uint8_t)((best_idx + 1u) % g_task_count);
    }
    port_exit_critical(pm);

    /* 3. Thuc thi task duoc chon */
    if (best != NULL) {
        best->entry(best);

        pm = port_enter_critical();
        g_current = NULL;
        /* Neu task khong tu chuyen sang BLOCKED trong luc chay thi tra ve READY */
        if (best->state == TASK_RUNNING) {
            best->state = TASK_READY;
        }
        port_exit_critical(pm);
    }

    /* 4. Cap nhat thong ke chu ky 64-bit trong vung gang */
    uint32_t dt = port_cycles_get() - t_start;
    pm = port_enter_critical();
    g_total_cycles += dt;
    if (best == NULL) {
        g_idle_cycles += dt;
    }
    port_exit_critical(pm);
}

uint64_t sched_get_idle_cycles(void) {
    uint32_t pm = port_enter_critical();
    uint64_t v  = g_idle_cycles;
    port_exit_critical(pm);
    return v;
}

uint64_t sched_get_total_cycles(void) {
    uint32_t pm = port_enter_critical();
    uint64_t v  = g_total_cycles;
    port_exit_critical(pm);
    return v;
}

void sched_reset_stats(void) {
    uint32_t pm = port_enter_critical();
    g_idle_cycles  = 0u;
    g_total_cycles = 0u;
    port_exit_critical(pm);
}