#ifndef __LED_H
#define __LED_H

#include "./SYSTEM/sys/sys.h"

/* LED0: C8T6 板载指示灯 PC13 (硬件低电平点亮, 用于指示DHT11采集心跳) */
#define LED0_GPIO_PORT                  GPIOC
#define LED0_GPIO_PIN                   GPIO_PIN_13
#define LED0_GPIO_CLK_ENABLE()          do { __HAL_RCC_GPIOC_CLK_ENABLE(); } while (0)

/* LED1: 网关受控外接灯 PB12 (高电平点亮: LED长脚接PB12, 短脚串330Ω电阻接GND) */
#define LED1_GPIO_PORT                  GPIOB
#define LED1_GPIO_PIN                   GPIO_PIN_12
#define LED1_GPIO_CLK_ENABLE()          do { __HAL_RCC_GPIOB_CLK_ENABLE(); } while (0)

/* 统一语义: 传入 1 = 点亮, 传入 0 = 熄灭 */
#define LED0(x)         HAL_GPIO_WritePin(LED0_GPIO_PORT, LED0_GPIO_PIN, (x) ? GPIO_PIN_RESET : GPIO_PIN_SET)
#define LED1(x)         HAL_GPIO_WritePin(LED1_GPIO_PORT, LED1_GPIO_PIN, (x) ? GPIO_PIN_SET   : GPIO_PIN_RESET)

#define LED0_TOGGLE()   HAL_GPIO_TogglePin(LED0_GPIO_PORT, LED0_GPIO_PIN)
#define LED1_TOGGLE()   HAL_GPIO_TogglePin(LED1_GPIO_PORT, LED1_GPIO_PIN)
#define LED1_READ()     ((HAL_GPIO_ReadPin(LED1_GPIO_PORT, LED1_GPIO_PIN) == GPIO_PIN_SET) ? 1U : 0U)

void led_init(void);

#endif
