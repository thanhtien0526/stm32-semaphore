#include "port.h"
#include <stdio.h>

static uint32_t      g_fake_tick   = 0u;
static uint32_t      g_fake_cycles = 0u;
static port_isr_cb_t g_timer_cb    = NULL;
static port_isr_cb_t g_btn_cb[2]   = { NULL, NULL };

/* Ham dieu khien gia lap rieng cho unit test tren PC */
void stub_reset(void) {
    g_fake_tick   = 0u;
    g_fake_cycles = 0u;
    g_timer_cb    = NULL;
    g_btn_cb[0]   = NULL;
    g_btn_cb[1]   = NULL;
}

void stub_tick_advance(uint32_t ms) {
    g_fake_tick += ms;
}

void stub_trigger_timer_isr(void) {
    if (g_timer_cb != NULL) {
        g_timer_cb();
    }
}

/* Hien thuc giao dien port.h cho moi truong PC */
void     port_init(void) {}
uint32_t port_enter_critical(void) { return 0u; }
void     port_exit_critical(uint32_t primask) { (void)primask; }
uint32_t port_tick_get(void) { return g_fake_tick; }
uint32_t port_cycles_get(void) { g_fake_cycles += 10u; return g_fake_cycles; }
void     port_led_set(port_led_t led, uint8_t on) { (void)led; (void)on; }
void     port_led_toggle(port_led_t led) { (void)led; }
uint16_t port_adc_read(void) { return 2048u; }
void     port_sample_timer_start(uint32_t period_us) { (void)period_us; }
void     port_sample_timer_stop(void) {}

void port_uart_send(const uint8_t *data, uint16_t len) {
    if (data != NULL && len > 0u) {
        fwrite(data, 1u, len, stdout);
    }
}

void port_register_timer_cb(port_isr_cb_t cb) {
    g_timer_cb = cb;
}

void port_register_btn_cb(port_btn_t btn, port_isr_cb_t cb) {
    if (btn <= PORT_BTN_FLUSH) {
        g_btn_cb[btn] = cb;
    }
}