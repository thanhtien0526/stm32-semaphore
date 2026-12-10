#include "sem.h"
#include "sched.h"
#include "port.h"
#include <stddef.h>
#include <stdio.h>

static uint8_t g_next_sem_id = 1u;

/* ---------- Ham noi bo quan ly danh sach cho (goi ben trong vung gang) ---------- */

static void waitlist_push(sem_t *sem, task_t *t) {
    t->next_wait = NULL;
    if (sem->wait_head == NULL) {
        sem->wait_head = t;
        return;
    }

    if (sem->order == WAIT_FIFO) {
        task_t *p = sem->wait_head;
        while (p->next_wait != NULL) {
            p = p->next_wait;
        }
        p->next_wait = t;
    } else {
        /* WAIT_PRIO: priority nho hon xep truoc; cung priority giu thu tu FIFO */
        if (t->priority < sem->wait_head->priority) {
            t->next_wait   = sem->wait_head;
            sem->wait_head = t;
            return;
        }
        task_t *p = sem->wait_head;
        while (p->next_wait != NULL && p->next_wait->priority <= t->priority) {
            p = p->next_wait;
        }
        t->next_wait = p->next_wait;
        p->next_wait = t;
    }
}

static task_t *waitlist_pop(sem_t *sem) {
    task_t *head = sem->wait_head;
    if (head != NULL) {
        sem->wait_head  = head->next_wait;
        head->next_wait = NULL;
    }
    return head;
}

static uint8_t waitlist_remove(sem_t *sem, task_t *target) {
    task_t *prev = NULL;
    task_t *cur  = sem->wait_head;

    while (cur != NULL) {
        if (cur == target) {
            if (prev == NULL) {
                sem->wait_head = cur->next_wait;
            } else {
                prev->next_wait = cur->next_wait;
            }
            cur->next_wait = NULL;
            return 1u;
        }
        prev = cur;
        cur  = cur->next_wait;
    }
    return 0u;
}

/* ---------- Bo API Semaphore ---------- */

sem_status_t sem_create(sem_t *sem, sem_type_t type, uint16_t init,
                        uint16_t max_count, sem_order_t order) {
    if (sem == NULL) {
        return SEM_ERR_PARAM;
    }
    if (type == SEM_COUNTING && max_count > 0u && init > max_count) {
        return SEM_ERR_PARAM;
    }

    uint32_t pm = port_enter_critical();
    sem->id         = g_next_sem_id++;
    sem->active     = 1u;
    sem->type       = type;
    sem->order      = order;
    sem->owner      = NULL;
    sem->lock_count = 0u;
    sem->wait_head  = NULL;

    if (type == SEM_BINARY) {
        sem->count     = (init > 0u) ? 1u : 0u;
        sem->max_count = 1u;
    } else if (type == SEM_MUTEX) {
        sem->count     = 1u; /* 1 = unlocked, 0 = locked */
        sem->max_count = 1u;
    } else {
        sem->count     = init;
        sem->max_count = max_count; /* 0 = unbounded */
    }
    port_exit_critical(pm);
    return SEM_OK;
}

sem_status_t sem_delete(sem_t *sem) {
    if (sem == NULL) {
        return SEM_ERR_PARAM;
    }

    uint32_t pm = port_enter_critical();
    if (!sem->active) {
        port_exit_critical(pm);
        return SEM_ERR_PARAM;
    }

    sem->active     = 0u;
    sem->count      = 0u;
    sem->owner      = NULL;
    sem->lock_count = 0u;

    task_t *t;
    while ((t = waitlist_pop(sem)) != NULL) {
        t->wait_sem    = NULL;
        t->has_timeout = 0u;
        t->wait_res    = SEM_ERR_DELETED;
        t->state       = TASK_READY;
    }
    port_exit_critical(pm);
    return SEM_OK;
}

sem_status_t sem_acquire(sem_t *sem, uint32_t timeout_ms) {
    if (sem == NULL) {
        return SEM_ERR_PARAM;
    }

    task_t *cur = sched_current_task();
    uint32_t pm = port_enter_critical();

    if (!sem->active) {
        port_exit_critical(pm);
        return SEM_ERR_DELETED;
    }

    if (sem->type == SEM_MUTEX) {
        if (cur == NULL) {
            port_exit_critical(pm);
            return SEM_ERR_PARAM;
        }
        if (sem->owner == NULL) {
            sem->count      = 0u;
            sem->owner      = cur;
            sem->lock_count = 1u;
            port_exit_critical(pm);
            return SEM_OK;
        }
        if (sem->owner == cur) {
            /* Khoa de quy (recursive mutex) */
            if (sem->lock_count == 255u) {
                port_exit_critical(pm);
                return SEM_ERR_FULL;
            }
            sem->lock_count++;
            port_exit_critical(pm);
            return SEM_OK;
        }
    } else {
        if (sem->count > 0u) {
            sem->count--;
            port_exit_critical(pm);
            return SEM_OK;
        }
    }

    /* Khong co token -> kiem tra che do cho */
    if (timeout_ms == SEM_NO_WAIT) {
        port_exit_critical(pm);
        return SEM_TIMEOUT;
    }
    if (cur == NULL) {
        port_exit_critical(pm);
        return SEM_ERR_PARAM;
    }

    cur->state    = TASK_BLOCKED;
    cur->wait_sem = sem;
    cur->wait_res = SEM_WOULD_BLOCK;
    if (timeout_ms == SEM_WAIT_FOREVER) {
        cur->has_timeout = 0u;
        cur->wake_tick   = 0u;
    } else {
        cur->has_timeout = 1u;
        cur->wake_tick   = port_tick_get() + timeout_ms;
    }
    waitlist_push(sem, cur);

    port_exit_critical(pm);
    return SEM_WOULD_BLOCK;
}

static sem_status_t sem_release_internal(sem_t *sem, uint8_t from_isr) {
    if (sem == NULL) {
        return SEM_ERR_PARAM;
    }

    uint32_t pm = port_enter_critical();
    if (!sem->active) {
        port_exit_critical(pm);
        return SEM_ERR_DELETED;
    }

    if (sem->type == SEM_MUTEX) {
        if (from_isr) {
            /* Quy tac giao trinh: ISR khong duoc unlock mutex */
            port_exit_critical(pm);
            return SEM_ERR_OWNER;
        }
        task_t *cur = sched_current_task();
        if (sem->owner == NULL || sem->owner != cur) {
            port_exit_critical(pm);
            return SEM_ERR_OWNER;
        }
        sem->lock_count--;
        if (sem->lock_count > 0u) {
            port_exit_critical(pm);
            return SEM_OK;
        }

        task_t *next = waitlist_pop(sem);
        if (next != NULL) {
            /* Chuyen thang quyen so huu mutex cho task duoc danh thuc */
            sem->owner      = next;
            sem->lock_count = 1u;
            sem->count      = 0u;
            next->wait_sem    = NULL;
            next->has_timeout = 0u;
            next->wait_res    = SEM_OK;
            next->state       = TASK_READY;
        } else {
            sem->owner = NULL;
            sem->count = 1u;
        }
        port_exit_critical(pm);
        return SEM_OK;
    }

    /* Binary & Counting semaphore */
    task_t *next = waitlist_pop(sem);
    if (next != NULL) {
        next->wait_sem    = NULL;
        next->has_timeout = 0u;
        next->wait_res    = SEM_OK;
        next->state       = TASK_READY;
        port_exit_critical(pm);
        return SEM_OK;
    }

    if (sem->type == SEM_BINARY) {
        sem->count = 1u;
    } else {
        if ((sem->max_count > 0u && sem->count >= sem->max_count) ||
            sem->count == 0xFFFFu) {
            port_exit_critical(pm);
            return SEM_ERR_FULL;
        }
        sem->count++;
    }

    port_exit_critical(pm);
    return SEM_OK;
}

sem_status_t sem_release(sem_t *sem) {
    return sem_release_internal(sem, 0u);
}

sem_status_t sem_release_from_isr(sem_t *sem) {
    return sem_release_internal(sem, 1u);
}

sem_status_t sem_flush(sem_t *sem) {
    if (sem == NULL) {
        return SEM_ERR_PARAM;
    }

    uint32_t pm = port_enter_critical();
    if (!sem->active) {
        port_exit_critical(pm);
        return SEM_ERR_DELETED;
    }

    task_t *t;
    while ((t = waitlist_pop(sem)) != NULL) {
        t->wait_sem    = NULL;
        t->has_timeout = 0u;
        t->wait_res    = SEM_FLUSHED;
        t->state       = TASK_READY;
    }
    port_exit_critical(pm);
    return SEM_OK;
}

void sem_timeout_remove(task_t *task) {
    if (task == NULL) {
        return;
    }

    uint32_t pm = port_enter_critical();
    if (task->state == TASK_BLOCKED && task->has_timeout && task->wait_sem != NULL) {
        /* Phep tru co dau xu ly an toan tran bo dem tick 32-bit */
        if ((int32_t)(port_tick_get() - task->wake_tick) >= 0) {
            waitlist_remove(task->wait_sem, task);
            task->wait_sem    = NULL;
            task->has_timeout = 0u;
            task->wait_res    = SEM_TIMEOUT;
            task->state       = TASK_READY;
        }
    }
    port_exit_critical(pm);
}

sem_status_t sem_info(const sem_t *sem, sem_info_t *out_info) {
    if (sem == NULL || out_info == NULL) {
        return SEM_ERR_PARAM;
    }

    uint32_t pm = port_enter_critical();
    if (!sem->active) {
        port_exit_critical(pm);
        return SEM_ERR_DELETED;
    }

    uint8_t waiting = 0u;
    for (const task_t *p = sem->wait_head; p != NULL; p = p->next_wait) {
        waiting++;
    }

    out_info->id            = sem->id;
    out_info->type          = sem->type;
    out_info->order         = sem->order;
    out_info->count         = sem->count;
    out_info->max_count     = sem->max_count;
    out_info->waiting_count = waiting;
    out_info->owner_id      = (sem->owner != NULL) ? sem->owner->id : 0u;
    out_info->lock_count    = sem->lock_count;
    port_exit_critical(pm);
    return SEM_OK;
}

void sem_show_blocked(const sem_t *sem) {
    if (sem == NULL) {
        return;
    }

    uint8_t ids[SCHED_MAX_TASKS];
    uint8_t n = 0u;
    uint8_t sem_id = 0u;
    uint8_t active = 0u;
    uint16_t cnt = 0u;

    /* Sao chep nhanh danh sach ID trong vung gang, in UART ben ngoai */
    uint32_t pm = port_enter_critical();
    sem_id = sem->id;
    active = sem->active;
    if (active) {
        cnt = sem->count;
        for (const task_t *p = sem->wait_head; p != NULL && n < SCHED_MAX_TASKS; p = p->next_wait) {
            ids[n++] = p->id;
        }
    }
    port_exit_critical(pm);

    char buf[96];
    if (!active) {
        int len = snprintf(buf, sizeof(buf), "[SEM#%u DELETED]\r\n", sem_id);
        if (len > 0) {
            if (len >= (int)sizeof(buf)) {
                len = (int)sizeof(buf) - 1;
            }
            port_uart_send((const uint8_t *)buf, (uint16_t)len);
        }
        return;
    }

    int len = snprintf(buf, sizeof(buf), "[SEM#%u cnt=%u] blocked(%u):", sem_id, cnt, n);
    if (len < 0) {
        return;
    }
    if (len >= (int)sizeof(buf)) {
        len = (int)sizeof(buf) - 1;
    }

    for (uint8_t i = 0u; i < n && len < (int)sizeof(buf) - 6; i++) {
        int added = snprintf(buf + len, sizeof(buf) - (size_t)len, " T%u", ids[i]);
        if (added > 0) {
            len += added;
            if (len >= (int)sizeof(buf)) {
                len = (int)sizeof(buf) - 1;
                break;
            }
        }
    }

    if (len < (int)sizeof(buf) - 3) {
        int added = snprintf(buf + len, sizeof(buf) - (size_t)len, "\r\n");
        if (added > 0) {
            len += added;
            if (len >= (int)sizeof(buf)) {
                len = (int)sizeof(buf) - 1;
            }
        }
    }

    port_uart_send((const uint8_t *)buf, (uint16_t)len);
}