#ifndef __LSENS_H
#define __LSENS_H

#include "./SYSTEM/sys/sys.h"

/* 光敏模块模拟输出 AO 接至 PA0 (对应 ADC1_IN0) */
#define LSENS_GPIO_PORT                 GPIOA
#define LSENS_GPIO_PIN                  GPIO_PIN_0
#define LSENS_GPIO_CLK_ENABLE()         do { __HAL_RCC_GPIOA_CLK_ENABLE(); } while (0)
#define LSENS_ADC_CHX                   ADC_CHANNEL_0

void lsens_init(void);
uint8_t lsens_get_val(void);

#endif
