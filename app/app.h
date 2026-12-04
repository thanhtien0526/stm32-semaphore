#ifndef APP_H
#define APP_H

#include <stdint.h>

/* Khoi tao Data Logger muc toi thieu (dung chung cho T8 va MVP):
 * - sample_period_us: chu ky ngat TIM2 (vi du 100000 = 100ms, giam dan khi do T8)
 * - use_counting:     1 = dung counting semaphore (chuan), 0 = binary (test mat mau T8)
 * - use_mutex:        1 = bao ve UART bang mutex (chuan), 0 = bo mutex (test tron log T8)
 */
void app_datalogger_init(uint32_t sample_period_us,
                         uint8_t use_counting,
                         uint8_t use_mutex);

/* Lay thong ke de in/do dac cho bang so sanh T8 */
uint32_t app_datalogger_get_isr_count(void);
uint32_t app_datalogger_get_proc_count(void);
uint32_t app_datalogger_get_lost_count(void);
uint32_t app_datalogger_get_last_latency_cycles(void);

/* Cac kich ban demo doc lap T1-T6 (se dien tiep vao app/demos.c) */
void app_demo_t1_init(void);
void app_demo_t2_init(void);
void app_demo_t3_init(uint32_t burst_period_us, uint8_t use_counting);
void app_demo_t4_init(uint8_t use_mutex);
void app_demo_t5_init(uint8_t use_mutex);
void app_demo_t6_init(void);
void app_bench_sem_cycles(uint32_t iterations);

#endif /* APP_H */