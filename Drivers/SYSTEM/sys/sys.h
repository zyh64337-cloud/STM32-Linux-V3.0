#ifndef __SYS_H
#define __SYS_H

#include "stm32f1xx.h"
#include "stm32f1xx_hal.h"

/* 1: 启用 FreeRTOS 支持 */
#define SYS_SUPPORT_OS      1

uint8_t sys_stm32_clock_init(uint32_t plln);

#endif
