#include "./BSP/LED/led.h"

void led_init(void)
{
    GPIO_InitTypeDef gpio_init = {0};

    LED0_GPIO_CLK_ENABLE();
    LED1_GPIO_CLK_ENABLE();

    gpio_init.Pin   = LED0_GPIO_PIN;
    gpio_init.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio_init.Pull  = GPIO_NOPULL;
    gpio_init.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(LED0_GPIO_PORT, &gpio_init);

    gpio_init.Pin   = LED1_GPIO_PIN;
    HAL_GPIO_Init(LED1_GPIO_PORT, &gpio_init);

    LED0(0);    /* 默认熄灭 */
    LED1(0);    /* 默认熄灭 */
}
