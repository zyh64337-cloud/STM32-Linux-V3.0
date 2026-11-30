#ifndef __ADC_H
#define __ADC_H

#include "./SYSTEM/sys/sys.h"

/* STM32F103C8T6 具备 ADC1/ADC2 (无F407的ADC3), 此处使用 ADC1 */
#define ADC_ADCX                        ADC1
#define ADC_ADCX_CLK_ENABLE()           do { __HAL_RCC_ADC1_CLK_ENABLE(); } while (0)

void adc_init(void);
uint32_t adc_get_result(uint32_t ch);
uint32_t adc_get_result_average(uint32_t ch, uint8_t times);

#endif
