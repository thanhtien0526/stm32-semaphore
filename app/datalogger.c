#include "app.h"
#include "port.h"
#include "sched.h"
#include "sem.h"
#include <stdio.h>

#define DL_AVG_WINDOW     4u
#define DL_SAMPLE_MAX_CNT 32u

static volatile uint8_t s_dl_running   = 1u;
static uint32_t         s_dl_period_us = 100000u;

/* Callback ngat nut PA0: dao trang thai chay/dung TIM2 (khong goi UART trong ISR) */
static void dl_on_btn_start_isr(void) {
    s_dl_running ^= 1u;
    if (s_dl_running) {
        port_sample_timer_start(s_dl_period_us);
        port_led_set(PORT_LED_1, 1u); /* PB13 sang: dang lay mau */
    } else {
        port_sample_timer_stop();
        port_led_set(PORT_LED_1, 0u); /* PB13 tat: dang tam dung */
    }
}

static volatile uint8_t s_dl_flush_req = 0u;

/* Callback ngat nut PA1: chi bat co, KHONG goi UART trong ISR */
static void dl_on_btn_flush_isr(void) {
    s_dl_flush_req = 1u;
}
static sem_t  g_sem_sample;
static sem_t  g_sem_full;
static sem_t  g_mutex_uart;

static task_t g_task_process;
static task_t g_task_log;

static uint8_t  g_use_mutex = 1u;

/* Du lieu chia se giua ISR, Task_Process va Task_Log */
static volatile uint32_t g_isr_count         = 0u;
static volatile uint32_t g_isr_cycles        = 0u;
static uint32_t          g_proc_count        = 0u;
static uint32_t          g_last_latency      = 0u;

static uint16_t g_adc_ring[DL_AVG_WINDOW];
static uint8_t  g_ring_idx   = 0u;
static uint8_t  g_ring_fill  = 0u;

static uint16_t g_latest_raw = 0u;
static uint16_t g_latest_avg = 0u;
static uint32_t g_latest_seq = 0u;

/* ---------- ISR Timer lay mau (giu that ngan, khong doc ADC trong ISR) ---------- */
static void dl_timer_isr(void) {
    g_isr_cycles = port_cycles_get();
    g_isr_count++;
    (void)sem_release_from_isr(&g_sem_sample);
}

static uint16_t dl_moving_avg(uint16_t raw) {
    g_adc_ring[g_ring_idx] = raw;
    g_ring_idx = (uint8_t)((g_ring_idx + 1u) % DL_AVG_WINDOW);
    if (g_ring_fill < DL_AVG_WINDOW) {
        g_ring_fill++;
    }

    uint32_t sum = 0u;
    for (uint8_t i = 0u; i < g_ring_fill; i++) {
        sum += g_adc_ring[i];
    }
    return (uint16_t)(sum / g_ring_fill);
}

/* ---------- Task_Process: doi sem_sample -> doc ADC -> loc -> bao Task_Log ---------- */
static void task_process_entry(task_t *self) {
    sem_status_t st;

    switch (self->step) {
    case 0u:
        st = sem_acquire(&g_sem_sample, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        /* fall through */

    case 1u:
        if (self->wait_res == SEM_OK) {
            g_last_latency = port_cycles_get() - g_isr_cycles;
            uint16_t raw   = port_adc_read();
            uint16_t avg   = dl_moving_avg(raw);

            g_proc_count++;
            g_latest_raw = raw;
            g_latest_avg = avg;
            g_latest_seq = g_proc_count;

            port_led_toggle(PORT_LED_0);
            (void)sem_release(&g_sem_full);
        }
        self->step = 0u;
        break;

    default:
        self->step = 0u;
        break;
    }
}

/* ---------- Task_Log: doi sem_full -> lock mutex_uart -> in UART -> unlock ---------- */
static void task_log_entry(task_t *self) {
    sem_status_t st;

    switch (self->step) {
    case 0u:
        st = sem_acquire(&g_sem_full, SEM_WAIT_FOREVER);
        if (st == SEM_WOULD_BLOCK) {
            self->step = 1u;
            return;
        }
        self->wait_res = st;
        /* fall through */

    case 1u:
        if (self->wait_res != SEM_OK) {
            self->step = 0u;
            break;
        }
        if (g_use_mutex) {
            st = sem_acquire(&g_mutex_uart, SEM_WAIT_FOREVER);
            if (st == SEM_WOULD_BLOCK) {
                self->step = 2u;
                return;
            }
            self->wait_res = st;
        } else {
            self->wait_res = SEM_OK;
        }
        /* fall through */

    case 2u:
        if (self->wait_res == SEM_OK) {
            uint32_t isr_now = g_isr_count;
            uint32_t lost    = (isr_now > g_proc_count) ? (isr_now - g_proc_count) : 0u;
            char buf[96];
            int len = snprintf(
                buf, sizeof(buf),
                "[DL] seq=%lu isr=%lu lost=%lu raw=%u avg=%u lat=%lu\r\n",
                (unsigned long)g_latest_seq,
                (unsigned long)isr_now,
                (unsigned long)lost,
                (unsigned int)g_latest_raw,
                (unsigned int)g_latest_avg,
                (unsigned long)g_last_latency
            );
            if (len > 0) {
                    port_uart_send((const uint8_t *)buf, (uint16_t)len);
                }
                port_led_toggle(PORT_LED_1);

                /* Xu ly xa bo dem khi bam nut PA1 (van dang giu g_mutex_uart) */
                uint8_t do_flush = 0u;
                uint32_t pm = port_enter_critical();
                if (s_dl_flush_req) {
                    s_dl_flush_req = 0u;
                    do_flush = 1u;
                }
                port_exit_critical(pm);

                if (do_flush) {
                    port_led_toggle(PORT_LED_2);
                    const char msg[] = "[FLUSH] Buffer flushed by PA1\r\n";
                    port_uart_send((const uint8_t *)msg, (uint16_t)(sizeof(msg) - 1u));
                }

                if (g_use_mutex) {
                    (void)sem_release(&g_mutex_uart);
                }
            }
            self->step = 0u;
            break;
    }
}

void app_datalogger_init(uint32_t sample_period_us,
                         uint8_t use_counting,
                         uint8_t use_mutex) {
    sched_init();

    g_use_mutex    = use_mutex;
    g_isr_count    = 0u;
    g_isr_cycles   = 0u;
    g_proc_count   = 0u;
    g_last_latency = 0u;
    g_ring_idx     = 0u;
    g_ring_fill    = 0u;

    if (use_counting) {
        (void)sem_create(&g_sem_sample, SEM_COUNTING, 0u, DL_SAMPLE_MAX_CNT, WAIT_PRIO);
    } else {
        (void)sem_create(&g_sem_sample, SEM_BINARY, 0u, 1u, WAIT_PRIO);
    }
    (void)sem_create(&g_sem_full,   SEM_COUNTING, 0u, DL_SAMPLE_MAX_CNT, WAIT_PRIO);
    (void)sem_create(&g_mutex_uart, SEM_MUTEX,    1u, 1u,                WAIT_PRIO);

    /* Task_Process uu tien cao hon Task_Log de uu tien lay mau khong bi mat */
    (void)sched_add_task(&g_task_process, 1u, 1u, task_process_entry);
    (void)sched_add_task(&g_task_log,     2u, 2u, task_log_entry);

    port_register_timer_cb(dl_timer_isr);
    port_sample_timer_start(sample_period_us);
    s_dl_period_us = sample_period_us;
    s_dl_running   = 1u;
    port_led_set(PORT_LED_1, 1u);
    port_register_btn_cb(PORT_BTN_START, dl_on_btn_start_isr);
    s_dl_flush_req = 0u;
    port_register_btn_cb(PORT_BTN_FLUSH, dl_on_btn_flush_isr);
}

uint32_t app_datalogger_get_isr_count(void)           { return g_isr_count; }
uint32_t app_datalogger_get_proc_count(void)          { return g_proc_count; }
uint32_t app_datalogger_get_last_latency_cycles(void) { return g_last_latency; }

uint32_t app_datalogger_get_lost_count(void) {
    uint32_t isr_now = g_isr_count;
    return (isr_now > g_proc_count) ? (isr_now - g_proc_count) : 0u;
}
