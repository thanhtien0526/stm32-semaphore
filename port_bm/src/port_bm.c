#include "port.h"
#include "stm32f1xx.h"
#include <stddef.h>

uint32_t SystemCoreClock = 8000000U;
void SystemInit(void) {}

static volatile uint32_t s_ticks = 0;
static port_isr_cb_t s_timer_cb  = NULL;
static port_isr_cb_t s_btn_cb[2] = { NULL, NULL };

/* 1. Clock 72 MHz tu HSE 8 MHz (PLL x9, AHB=72MHz, APB1=36MHz, APB2=72MHz, ADC=12MHz) */
static void clock_init(void) {
    RCC->CR |= RCC_CR_HSEON;
    while (!(RCC->CR & RCC_CR_HSERDY));

    FLASH->ACR |= FLASH_ACR_PRFTBE;
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_2;

    RCC->CFGR &= ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2 | RCC_CFGR_ADCPRE);
    RCC->CFGR |= (RCC_CFGR_HPRE_DIV1 |
                  RCC_CFGR_PPRE1_DIV2 |
                  RCC_CFGR_PPRE2_DIV1 |
                  RCC_CFGR_ADCPRE_DIV6);

    RCC->CFGR &= ~(RCC_CFGR_PLLSRC | RCC_CFGR_PLLXTPRE | RCC_CFGR_PLLMULL);
    RCC->CFGR |= (RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL9);

    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY));

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL);

    SystemCoreClock = 72000000U;
}

/* 2. GPIO: 3 LED (PB12..14 Output PP) & 2 Nut nhan EXTI (PA0..1 Pull-Up, Falling Edge) */
static void gpio_exti_init(void) {
    RCC->APB2ENR |= (RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN | RCC_APB2ENR_AFIOEN);

    /* PB12, PB13, PB14: Output Push-Pull 2 MHz (MODE=10, CNF=00 -> 0x2) */
    GPIOB->CRH = (GPIOB->CRH & ~0x0FFF0000U) | 0x02220000U;
    GPIOB->BSRR = (GPIO_BSRR_BR12 | GPIO_BSRR_BR13 | GPIO_BSRR_BR14);

    /* PA0, PA1: Input Pull-Up (MODE=00, CNF=10 -> 0x8, ODR=1) */
    GPIOA->CRL = (GPIOA->CRL & ~0x000000FFU) | 0x00000088U;
    GPIOA->ODR |= (GPIO_ODR_ODR0 | GPIO_ODR_ODR1);

    /* EXTI0 -> PA0, EXTI1 -> PA1, ngat canh xuong */
    AFIO->EXTICR[0] &= ~(AFIO_EXTICR1_EXTI0 | AFIO_EXTICR1_EXTI1);
    EXTI->IMR  |= (EXTI_IMR_MR0 | EXTI_IMR_MR1);
    EXTI->FTSR |= (EXTI_FTSR_TR0 | EXTI_FTSR_TR1);
    EXTI->RTSR &= ~(EXTI_RTSR_TR0 | EXTI_RTSR_TR1);
    EXTI->PR    = (EXTI_PR_PR0 | EXTI_PR_PR1);

    NVIC_SetPriority(EXTI0_IRQn, 2);
    NVIC_EnableIRQ(EXTI0_IRQn);
    NVIC_SetPriority(EXTI1_IRQn, 2);
    NVIC_EnableIRQ(EXTI1_IRQn);
}

/* 3. USART1: PA9 (TX AF-PP 50MHz), PA10 (RX Floating), 115200 8N1 */
static void uart1_init(void) {
    RCC->APB2ENR |= (RCC_APB2ENR_USART1EN | RCC_APB2ENR_IOPAEN);

    /* PA9: MODE=11, CNF=10 (0xB) | PA10: MODE=00, CNF=01 (0x4) */
    GPIOA->CRH = (GPIOA->CRH & ~0x00000FF0U) | 0x000004B0U;

    /* 72 MHz / 115200 = 625.0 -> Mantissa = 39 (0x27), Fraction = 1 (0x1) */
    USART1->BRR = (39U << 4) | 1U;
    USART1->CR1 = (USART_CR1_UE | USART_CR1_TE | USART_CR1_RE);
}

/* 4. ADC1: Kenh 16 (Cam bien nhiet do noi), thoi gian lay mau 239.5 cycles */
static void adc1_init(void) {
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;

    ADC1->CR1 = 0U;
    /* EXTSEL = 111 (SWSTART), EXTTRIG = 1, TSVREFE = 1 */
    ADC1->CR2 = (ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG | ADC_CR2_TSVREFE);

    /* Kenh 16 lay mau 239.5 cycles (SMP16 = 111) */
    ADC1->SMPR1 |= ADC_SMPR1_SMP16;

    /* 1 kenh chuyen doi duy nhat la kenh 16 */
    ADC1->SQR1 &= ~ADC_SQR1_L;
    ADC1->SQR3  = 16U;

    /* Bat ADC va hieu chuan (Calibration) */
    ADC1->CR2 |= ADC_CR2_ADON;
    for (volatile uint32_t i = 0; i < 1000U; i++) {
        __NOP();
    }

    ADC1->CR2 |= ADC_CR2_RSTCAL;
    while (ADC1->CR2 & ADC_CR2_RSTCAL);

    ADC1->CR2 |= ADC_CR2_CAL;
    while (ADC1->CR2 & ADC_CR2_CAL);
}

/* 5. TIM2: Timer 16-bit lay mau dinh ky */
static void tim2_init(void) {
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;

    NVIC_SetPriority(TIM2_IRQn, 1);
    NVIC_EnableIRQ(TIM2_IRQn);
}

static uint16_t led_to_pin(port_led_t led) {
    switch (led) {
        case PORT_LED_0: return (1U << 12);
        case PORT_LED_1: return (1U << 13);
        default:         return (1U << 14);
    }
}

/* ================= CAC HAM GIAO DIEN PORT.H ================= */

void port_init(void) {
    NVIC_SetPriorityGrouping(3); /* 4 bit preemption, 0 bit subpriority */

    clock_init();
    SysTick_Config(72000000U / 1000U); /* SysTick 1 ms */
    NVIC_SetPriority(SysTick_IRQn, 3);

    gpio_exti_init();
    uart1_init();
    adc1_init();
    tim2_init();

    /* Bat DWT->CYCCNT dem chu ky CPU */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t port_enter_critical(void) {
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    return primask;
}

void port_exit_critical(uint32_t primask) {
    __set_PRIMASK(primask);
}

uint32_t port_tick_get(void) {
    return s_ticks;
}

uint32_t port_cycles_get(void) {
    return DWT->CYCCNT;
}

void port_led_set(port_led_t led, uint8_t on) {
    uint16_t pin = led_to_pin(led);
    if (on) {
        GPIOB->BSRR = pin;
    } else {
        GPIOB->BSRR = ((uint32_t)pin << 16);
    }
}

void port_led_toggle(port_led_t led) {
    uint16_t pin = led_to_pin(led);
    if (GPIOB->ODR & pin) {
        GPIOB->BSRR = ((uint32_t)pin << 16);
    } else {
        GPIOB->BSRR = pin;
    }
}

void port_uart_send(const uint8_t *data, uint16_t len) {
    if (data == NULL || len == 0U) return;
    for (uint16_t i = 0; i < len; i++) {
        while (!(USART1->SR & USART_SR_TXE));
        USART1->DR = data[i];
    }
    while (!(USART1->SR & USART_SR_TC));
}

uint16_t port_adc_read(void) {
    ADC1->SR &= ~ADC_SR_EOC;
    ADC1->CR2 |= ADC_CR2_SWSTART;
    while (!(ADC1->SR & ADC_SR_EOC));
    return (uint16_t)(ADC1->DR & 0x0FFFU);
}

void port_sample_timer_start(uint32_t period_us) {
    if (period_us == 0U) period_us = 1U;

    TIM2->CR1  &= ~TIM_CR1_CEN;
    TIM2->DIER &= ~TIM_DIER_UIE;

    uint32_t div = (period_us + 65534U) / 65535U;
    uint32_t psc = 72U * div;
    uint32_t arr = period_us / div;
    if (psc > 65536U) psc = 65536U;
    if (arr == 0U) arr = 1U;

    TIM2->PSC = (uint16_t)(psc - 1U);
    TIM2->ARR = (uint16_t)(arr - 1U);
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR  = ~TIM_SR_UIF;
    TIM2->CNT = 0U;

    TIM2->DIER |= TIM_DIER_UIE;
    TIM2->CR1  |= TIM_CR1_CEN;
}

void port_sample_timer_stop(void) {
    TIM2->CR1  &= ~TIM_CR1_CEN;
    TIM2->DIER &= ~TIM_DIER_UIE;
}

void port_register_timer_cb(port_isr_cb_t cb) {
    s_timer_cb = cb;
}

void port_register_btn_cb(port_btn_t btn, port_isr_cb_t cb) {
    if (btn == PORT_BTN_START || btn == PORT_BTN_FLUSH) {
        s_btn_cb[btn] = cb;
    }
}

/* ================= TRINH PHUC VU NGAT (ISR) ================= */

void SysTick_Handler(void) {
    s_ticks++;
}

void TIM2_IRQHandler(void) {
    if (TIM2->SR & TIM_SR_UIF) {
        TIM2->SR = ~TIM_SR_UIF;
        if (s_timer_cb != NULL) {
            s_timer_cb();
        }
    }
}

void EXTI0_IRQHandler(void) {
    if (EXTI->PR & EXTI_PR_PR0) {
        EXTI->PR = EXTI_PR_PR0;
        if (s_btn_cb[PORT_BTN_START] != NULL) {
            s_btn_cb[PORT_BTN_START]();
        }
    }
}

void EXTI1_IRQHandler(void) {
    if (EXTI->PR & EXTI_PR_PR1) {
        EXTI->PR = EXTI_PR_PR1;
        if (s_btn_cb[PORT_BTN_FLUSH] != NULL) {
            s_btn_cb[PORT_BTN_FLUSH]();
        }
    }
}
