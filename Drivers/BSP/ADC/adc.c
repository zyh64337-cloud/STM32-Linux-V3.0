#include "./BSP/ADC/adc.h"
#include "./SYSTEM/delay/delay.h"

static ADC_HandleTypeDef g_adc1_handle;

/**
 * @brief   初始化 ADC1 (F103 ADC时钟上限14MHz: 72MHz / 6 = 12MHz, 含硬件自校准)
 */
void adc_init(void)
{
    RCC_PeriphCLKInitTypeDef adc_clk_init = {0};

    ADC_ADCX_CLK_ENABLE();

    adc_clk_init.PeriphClockSelection = RCC_PERIPHCLK_ADC;
    adc_clk_init.AdcClockSelection    = RCC_ADCPCLK2_DIV6;
    HAL_RCCEx_PeriphCLKConfig(&adc_clk_init);

    g_adc1_handle.Instance                   = ADC_ADCX;
    g_adc1_handle.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    g_adc1_handle.Init.ScanConvMode          = ADC_SCAN_DISABLE;
    g_adc1_handle.Init.ContinuousConvMode    = DISABLE;
    g_adc1_handle.Init.NbrOfConversion       = 1;
    g_adc1_handle.Init.DiscontinuousConvMode = DISABLE;
    g_adc1_handle.Init.NbrOfDiscConversion   = 0;
    g_adc1_handle.Init.ExternalTrigConv      = ADC_SOFTWARE_START;
    HAL_ADC_Init(&g_adc1_handle);

    HAL_ADCEx_Calibration_Start(&g_adc1_handle);
}

uint32_t adc_get_result(uint32_t ch)
{
    ADC_ChannelConfTypeDef adc_ch = {0};

    adc_ch.Channel      = ch;
    adc_ch.Rank         = ADC_REGULAR_RANK_1;
    adc_ch.SamplingTime = ADC_SAMPLETIME_239CYCLES_5;
    HAL_ADC_ConfigChannel(&g_adc1_handle, &adc_ch);

    HAL_ADC_Start(&g_adc1_handle);
    HAL_ADC_PollForConversion(&g_adc1_handle, 10);
    return (uint16_t)HAL_ADC_GetValue(&g_adc1_handle);
}

uint32_t adc_get_result_average(uint32_t ch, uint8_t times)
{
    uint32_t sum = 0;
    uint8_t t;

    for (t = 0; t < times; t++)
    {
        sum += adc_get_result(ch);// 获取ADC转换结果
        delay_ms(5);// 延时5ms，避免采样过快
    }
    return sum / times;
}
