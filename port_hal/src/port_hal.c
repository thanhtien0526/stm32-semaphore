#include "port.h"
#include "stm32f1xx_hal.h"
#include <stddef.h>

#define BTN_DEBOUNCE_MS  150u

UART_HandleTypeDef huart1;
ADC_HandleTypeDef  hadc1;
TIM_HandleTypeDef  htim2;

static volatile port_isr_cb_t s_timer_cb  = NULL;
static volatile port_isr_cb_t s_btn_cb[2] = { NULL, NULL };

/* 1. Cau hinh Clock 72 MHz tu HSE 8 MHz */
static void SystemClock_Config(void) {
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
    RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    RCC_OscInitStruct.HSEState       = RCC_HSE_ON;
    RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
    RCC_OscInitStruct.PLL.PLLState   = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
    RCC_OscInitStruct.PLL.PLLMUL     = RCC_PLL_MUL9;
    HAL_RCC_OscConfig(&RCC_OscInitStruct);

    RCC_ClkInitStruct.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                       RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;   /* 72 MHz */
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;     /* 36 MHz (TIM2 = 72 MHz) */
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;     /* 72 MHz */
    HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2);

    /* Clock ADC = 72 MHz / 6 = 12 MHz */
    PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_ADC;
    PeriphClkInit.AdcClockSelection    = RCC_ADCPCLK2_DIV6;
    HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit);
}

/* 2. Khoi tao GPIO: 3 LED (PB12..14) & 2 Nut nhan EXTI (PA0..1) */
static void MX_GPIO_Init(void) {
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_AFIO_CLK_ENABLE();

    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14, GPIO_PIN_RESET);
    GPIO_InitStruct.Pin   = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14;
    GPIO_InitStruct.Mode  = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull  = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

    GPIO_InitStruct.Pin  = GPIO_PIN_0 | GPIO_PIN_1;
    GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    HAL_NVIC_SetPriority(EXTI0_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    HAL_NVIC_SetPriority(EXTI1_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(EXTI1_IRQn);
}

/* 3. Khoi tao USART1 (PA9 TX, PA10 RX, 115200 8N1) */
static void MX_USART1_Init(void) {
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitStruct.Pin   = GPIO_PIN_9;
    GPIO_InitStruct.Mode  = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    GPIO_InitStruct.Pin  = GPIO_PIN_10;
    GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    huart1.Instance          = USART1;
    huart1.Init.BaudRate     = 115200;
    huart1.Init.WordLength   = UART_WORDLENGTH_8B;
    huart1.Init.StopBits     = UART_STOPBITS_1;
    huart1.Init.Parity       = UART_PARITY_NONE;
    huart1.Init.Mode         = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&huart1);
}

/* 4. Khoi tao ADC1_IN16 (Cam bien nhiet do noi, 239.5 cycles) */
static void MX_ADC1_Init(void) {
    ADC_ChannelConfTypeDef sConfig = {0};

    __HAL_RCC_ADC1_CLK_ENABLE();

    hadc1.Instance                   = ADC1;
    hadc1.Init.ScanConvMode          = ADC_SCAN_DISABLE;
    hadc1.Init.ContinuousConvMode    = DISABLE;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConv      = ADC_SOFTWARE_START;
    hadc1.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion       = 1;
    HAL_ADC_Init(&hadc1);

    sConfig.Channel      = ADC_CHANNEL_TEMPSENSOR;
    sConfig.Rank         = ADC_REGULAR_RANK_1;
    sConfig.SamplingTime = ADC_SAMPLETIME_239CYCLES_5;
    HAL_ADC_ConfigChannel(&hadc1, &sConfig);

    HAL_ADCEx_Calibration_Start(&hadc1);
}

/* 5. Khoi tao TIM2 */
static void MX_TIM2_Init(void) {
    __HAL_RCC_TIM2_CLK_ENABLE();

    htim2.Instance           = TIM2;
    htim2.Init.Prescaler     = 72 - 1;
    htim2.Init.CounterMode   = TIM_COUNTERMODE_UP;
    htim2.Init.Period        = 1000 - 1;
    htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    HAL_TIM_Base_Init(&htim2);

    HAL_NVIC_SetPriority(TIM2_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
}

static uint16_t led_to_pin(port_led_t led) {
    switch (led) {
        case PORT_LED_0: return GPIO_PIN_12;
        case PORT_LED_1: return GPIO_PIN_13;
        default:         return GPIO_PIN_14;
    }
}

/* ================= CAC HAM GIAO DIEN PORT.H ================= */

void port_init(void) {
    HAL_Init();
    HAL_NVIC_SetPriorityGrouping(NVIC_PRIORITYGROUP_4);

    SystemClock_Config();
    /* Dat uu tien SysTick sau SystemClock_Config de khong bi HAL_RCC_ClockConfig ghi de */
    HAL_NVIC_SetPriority(SysTick_IRQn, 3, 0);

    MX_GPIO_Init();
    MX_USART1_Init();
    MX_ADC1_Init();
    MX_TIM2_Init();

    /* Bat bo dem chu ky loi DWT->CYCCNT */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t port_enter_critical(void) {
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    __asm volatile ("" ::: "memory");
    return primask;
}

void port_exit_critical(uint32_t primask) {
    __asm volatile ("" ::: "memory");
    __set_PRIMASK(primask);
}

uint32_t port_tick_get(void) {
    return HAL_GetTick();
}

uint32_t port_cycles_get(void) {
    return DWT->CYCCNT;
}

void port_led_set(port_led_t led, uint8_t on) {
    HAL_GPIO_WritePin(GPIOB, led_to_pin(led), on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void port_led_toggle(port_led_t led) {
    HAL_GPIO_TogglePin(GPIOB, led_to_pin(led));
}

void port_uart_send(const uint8_t *data, uint16_t len) {
    if (data == NULL || len == 0) return;
    HAL_UART_Transmit(&huart1, (uint8_t *)data, len, HAL_MAX_DELAY);
}

uint16_t port_adc_read(void) {
    HAL_ADC_Start(&hadc1);
    HAL_ADC_PollForConversion(&hadc1, 10);
    uint16_t val = (uint16_t)HAL_ADC_GetValue(&hadc1);
    HAL_ADC_Stop(&hadc1);
    return val;
}

void port_sample_timer_start(uint32_t period_us) {
    if (period_us < 2u) {
        period_us = 2u;
    }

    HAL_TIM_Base_Stop_IT(&htim2);

    /* TIM2 tren STM32F103 la timer 16-bit (ARR <= 65535), tu dong chia Prescaler neu period_us > 65535 */
    uint32_t div = (period_us + 65534u) / 65535u;
    uint32_t psc = 72u * div;
    uint32_t arr = period_us / div;
    if (psc > 65536u) {
        psc = 65536u;
    }
    if (arr < 2u) {
        arr = 2u;
    } else if (arr > 65536u) {
        arr = 65536u;
    }

    htim2.Init.Prescaler = psc - 1u;
    htim2.Init.Period    = arr - 1u;
    HAL_TIM_Base_Init(&htim2);

    __HAL_TIM_SET_COUNTER(&htim2, 0);
    __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_UPDATE);
    HAL_TIM_Base_Start_IT(&htim2);
}

void port_sample_timer_stop(void) {
    HAL_TIM_Base_Stop_IT(&htim2);
}

void port_register_timer_cb(port_isr_cb_t cb) {
    uint32_t pm = port_enter_critical();
    s_timer_cb = cb;
    port_exit_critical(pm);
}

void port_register_btn_cb(port_btn_t btn, port_isr_cb_t cb) {
    if (btn == PORT_BTN_START || btn == PORT_BTN_FLUSH) {
        uint32_t pm = port_enter_critical();
        s_btn_cb[btn] = cb;
        port_exit_critical(pm);
    }
}

/* ================= TRINH PHUC VU NGAT (ISR) ================= */

void SysTick_Handler(void) {
    HAL_IncTick();
}

void TIM2_IRQHandler(void) {
    HAL_TIM_IRQHandler(&htim2);
}

void EXTI0_IRQHandler(void) {
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_0);
}

void EXTI1_IRQHandler(void) {
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_1);
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim) {
    if (htim->Instance == TIM2) {
        port_isr_cb_t cb = s_timer_cb;
        if (cb != NULL) {
            cb();
        }
    }
}

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin) {
    static uint32_t last_tick[2] = { 0u, 0u };
    uint32_t now = HAL_GetTick();

    if (GPIO_Pin == GPIO_PIN_0) {
        if ((uint32_t)(now - last_tick[PORT_BTN_START]) >= BTN_DEBOUNCE_MS) {
            last_tick[PORT_BTN_START] = now;
            port_isr_cb_t cb = s_btn_cb[PORT_BTN_START];
            if (cb != NULL) {
                cb();
            }
        }
    } else if (GPIO_Pin == GPIO_PIN_1) {
        if ((uint32_t)(now - last_tick[PORT_BTN_FLUSH]) >= BTN_DEBOUNCE_MS) {
            last_tick[PORT_BTN_FLUSH] = now;
            port_isr_cb_t cb = s_btn_cb[PORT_BTN_FLUSH];
            if (cb != NULL) {
                cb();
            }
        }
    }
}