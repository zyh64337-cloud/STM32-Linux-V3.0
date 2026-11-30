#ifndef __DHT11_H
#define __DHT11_H

#include "./SYSTEM/sys/sys.h"

/* DHT11 DATA 引脚连接至 PA1 */
#define DHT11_DQ_GPIO_PORT              GPIOA
#define DHT11_DQ_GPIO_PIN               GPIO_PIN_1
#define DHT11_DQ_GPIO_CLK_ENABLE()      do { __HAL_RCC_GPIOA_CLK_ENABLE(); } while (0)

/* 开漏输出模式下: 写1释放总线由上拉电阻拉高并可直接读取输入电平, 写0主动拉低总线 */
#define DHT11_DQ_OUT(x)                 HAL_GPIO_WritePin(DHT11_DQ_GPIO_PORT, DHT11_DQ_GPIO_PIN, (x) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define DHT11_DQ_IN                     HAL_GPIO_ReadPin(DHT11_DQ_GPIO_PORT, DHT11_DQ_GPIO_PIN)

uint8_t dht11_init(void);
uint8_t dht11_check(void);
uint8_t dht11_read_data(uint8_t *temp, uint8_t *humi);

#endif
