#ifndef PORT_H
#define PORT_H

#include <stdint.h>

/* Quy uoc LED va nut nhan khop so do chan STM32F103C8T6:
 * LED: PB12, PB13, PB14 | Nut nhan: PA0 (EXTI0), PA1 (EXTI1) */
typedef enum {
    PORT_LED_0 = 0,
    PORT_LED_1 = 1,
    PORT_LED_2 = 2
} port_led_t;

typedef enum {
    PORT_BTN_START = 0,
    PORT_BTN_FLUSH = 1
} port_btn_t;

typedef void (*port_isr_cb_t)(void);

/* Khoi tao he thong: Clock 72MHz, GPIO, SysTick 1ms, DWT, USART1, ADC1, TIM2, EXTI */
void     port_init(void);

/* Vung gang (luu va khoi phuc PRIMASK de an toan khi goi long nhau) */
uint32_t port_enter_critical(void);
void     port_exit_critical(uint32_t primask);

/* Tick he thong (ms) va bo dem chu ky CPU (DWT->CYCCNT) */
uint32_t port_tick_get(void);
uint32_t port_cycles_get(void);

/* Ngoai vi phuc vu demo T1-T6 va Data Logger T8 */
void     port_led_set(port_led_t led, uint8_t on);
void     port_led_toggle(port_led_t led);
void     port_uart_send(const uint8_t *data, uint16_t len);
uint16_t port_adc_read(void);

/* Timer lay mau dinh ky (TIM2, don vi micro-giay) */
void     port_sample_timer_start(uint32_t period_us);
void     port_sample_timer_stop(void);

/* Dang ky callback ngat (trong callback chi goi sem_release_from_isr) */
void     port_register_timer_cb(port_isr_cb_t cb);
void     port_register_btn_cb(port_btn_t btn, port_isr_cb_t cb);

#endif /* PORT_H */