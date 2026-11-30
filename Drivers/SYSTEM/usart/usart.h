#ifndef __USART_H
#define __USART_H

#include <stdio.h>
#include "./SYSTEM/sys/sys.h"

/* 串口1引脚: PA9(TX), PA10(RX) */
#define USART_UX                        USART1
#define USART_UX_IRQn                   USART1_IRQn
#define USART_UX_CLK_ENABLE()           do { __HAL_RCC_USART1_CLK_ENABLE(); } while (0)

#define USART_TX_GPIO_PORT              GPIOA
#define USART_TX_GPIO_PIN               GPIO_PIN_9
#define USART_TX_GPIO_CLK_ENABLE()      do { __HAL_RCC_GPIOA_CLK_ENABLE(); } while (0)

#define USART_RX_GPIO_PORT              GPIOA
#define USART_RX_GPIO_PIN               GPIO_PIN_10
#define USART_RX_GPIO_CLK_ENABLE()      do { __HAL_RCC_GPIOA_CLK_ENABLE(); } while (0)

/* 下行控制命令编码 */
#define LED_CMD_OFF                     0
#define LED_CMD_ON                      1
#define LED_CMD_TOGGLE                  2

extern UART_HandleTypeDef g_uart1_handle;

void usart_init(uint32_t baudrate);

#endif
