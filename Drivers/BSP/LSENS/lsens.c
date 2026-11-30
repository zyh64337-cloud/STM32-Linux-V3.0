#include "./BSP/LSENS/lsens.h"
#include "./BSP/ADC/adc.h"

void lsens_init(void)
{
    GPIO_InitTypeDef gpio_init = {0};

    LSENS_GPIO_CLK_ENABLE();

    gpio_init.Pin  = LSENS_GPIO_PIN;
    gpio_init.Mode = GPIO_MODE_ANALOG;
    gpio_init.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(LSENS_GPIO_PORT, &gpio_init);

    adc_init();
}

/**
 * @brief   读取光照强度百分比 (0~100, 数值越大表示越亮)
 * @note    常规光敏模块光照越强 AO 电压越低, 因此用 100 - val 换算;
 *          若你的模块遮光时读数反而变大, 将最后一行改为 return (uint8_t)val; 即可
 */
uint8_t lsens_get_val(void)// 读取光照强度百分比
{
    uint32_t val = adc_get_result_average(LSENS_ADC_CHX, 10);// 获取ADC转换结果 
    val /= 40;                  /* 0~4095 映射至 0~102 */
    if (val > 100) val = 100;

    return (uint8_t)(100 - val);
}
