#ifndef SEM_H
#define SEM_H

#include <stdint.h>

#define SEM_NO_WAIT       0u
#define SEM_WAIT_FOREVER  0xFFFFFFFFu

typedef enum {
    SEM_OK = 0,
    SEM_WOULD_BLOCK,   /* Task vua bi block va dua vao wait_list -> can return ve scheduler */
    SEM_TIMEOUT,       /* Het thoi gian cho */
    SEM_FLUSHED,       /* Duoc danh thuc boi sem_flush() */
    SEM_ERR_DELETED,   /* Semaphore bi xoa trong luc task dang cho */
    SEM_ERR_OWNER,     /* Release mutex sai chu so huu */
    SEM_ERR_FULL,      /* Vuot max_count doi voi bounded counting semaphore */
    SEM_ERR_PARAM      /* Tham so NULL hoac khong hop le */
} sem_status_t;

typedef enum {
    SEM_BINARY = 0,
    SEM_COUNTING,
    SEM_MUTEX
} sem_type_t;

typedef enum {
    WAIT_FIFO = 0,
    WAIT_PRIO
} sem_order_t;

typedef enum {
    TASK_READY = 0,
    TASK_RUNNING,
    TASK_BLOCKED
} task_state_t;

typedef struct sem  sem_t;
typedef struct task task_t;
typedef void (*task_entry_t)(task_t *self);

/* Task Control Block (TCB) toi gian cho bo lap lich cong tac */
struct task {
    uint8_t       id;
    uint8_t       priority;      /* 0 = uu tien cao nhat (theo giao trinh) */
    task_state_t  state;
    uint16_t      step;          /* Nhan trang thai cua may trang thai */
    uint8_t       has_timeout;   /* 1 = dang cho co timeout, 0 = vo han */
    uint32_t      wake_tick;     /* Moc tick het han timeout */
    sem_status_t  wait_res;      /* Ly do duoc danh thuc (OK / TIMEOUT / FLUSHED / DELETED) */
    sem_t        *wait_sem;      /* Tro ve semaphore dang cho (de go khi timeout) */
    task_t       *next_wait;     /* Con tro noi vao task-waiting list */
    task_entry_t  entry;
};

/* Semaphore Control Block (SCB) */
struct sem {
    uint8_t      id;
    uint8_t      active;         /* 1 = dang hoat dong, 0 = da xoa */
    sem_type_t   type;
    sem_order_t  order;          /* Thu tu hang cho: WAIT_FIFO hoac WAIT_PRIO */
    uint16_t     count;          /* Token count (binary: 0/1; mutex: 1=unlocked, 0=locked) */
    uint16_t     max_count;      /* 0 = unbounded; >0 = bounded */
    task_t      *owner;          /* Chi dung cho mutex */
    uint8_t      lock_count;     /* Dem khoa de quy cho mutex */
    task_t      *wait_head;      /* Dau danh sach task dang cho */
};

/* Thong tin giam sat / go loi cho sem_info() */
typedef struct {
    uint8_t     id;
    sem_type_t  type;
    sem_order_t order;
    uint16_t    count;
    uint16_t    max_count;
    uint8_t     waiting_count;
    uint8_t     owner_id;
    uint8_t     lock_count;
} sem_info_t;

/* Bo API Semaphore */
sem_status_t sem_create(sem_t *sem, sem_type_t type, uint16_t init,
                        uint16_t max_count, sem_order_t order);
sem_status_t sem_delete(sem_t *sem);
sem_status_t sem_acquire(sem_t *sem, uint32_t timeout_ms);
sem_status_t sem_release(sem_t *sem);
sem_status_t sem_release_from_isr(sem_t *sem);
sem_status_t sem_flush(sem_t *sem);
sem_status_t sem_info(const sem_t *sem, sem_info_t *out_info);
void         sem_show_blocked(const sem_t *sem);

/* Ham noi bo cho sched.c goi khi 1 task bi het han timeout */
void         sem_timeout_remove(task_t *task);

#endif /* SEM_H */