#ifndef SCHED_H
#define SCHED_H

#include "sem.h"

#define SCHED_MAX_TASKS  10u

void     sched_init(void);
int      sched_add_task(task_t *task, uint8_t id, uint8_t priority, task_entry_t entry);
task_t  *sched_current_task(void);
void     sched_run_once(void);

/* Do tai CPU cho kich ban T8 bang DWT->CYCCNT (64-bit tranh tran @ 72MHz) */
uint64_t sched_get_idle_cycles(void);
uint64_t sched_get_total_cycles(void);
void     sched_reset_stats(void);

#endif /* SCHED_H */