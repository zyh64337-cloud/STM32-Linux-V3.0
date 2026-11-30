#include "./BSP/DHT11/dht11.h"
#include "./SYSTEM/delay/delay.h"

static void dht11_reset(void)
{
    DHT11_DQ_OUT(0);
    delay_ms(20);       /* 主机拉低至少 18ms */
    DHT11_DQ_OUT(1);
    delay_us(30);       /* 主机拉高 20~40us 等待应答 */
}

uint8_t dht11_check(void)
{
    uint8_t retry = 0;

    while (DHT11_DQ_IN && retry < 100)
    {
        retry++;
        delay_us(1);
    }
    if (retry >= 100) return 1;

    retry = 0;
    while (!DHT11_DQ_IN && retry < 100)
    {
        retry++;
        delay_us(1);
    }
    if (retry >= 100) return 1;

    return 0;
}

static uint8_t dht11_read_bit(void)
{
    uint8_t retry = 0;

    while (DHT11_DQ_IN && retry < 100)
    {
        retry++;
        delay_us(1);
    }

    retry = 0;
    while (!DHT11_DQ_IN && retry < 100)
    {
        retry++;
        delay_us(1);
    }

    /* 高电平持续 26~28us 表示 '0', 持续 70us 表示 '1', 在 40us 处采样区分 */
    delay_us(40);
    return DHT11_DQ_IN ? 1U : 0U;
}

static uint8_t dht11_read_byte(void)
{
    uint8_t i, data = 0;
    for (i = 0; i < 8; i++)
    {
        data <<= 1;
        data |= dht11_read_bit();
    }
    return data;
}

/**
 * @brief   读取一次 DHT11 温湿度数据
 * @retval  0: 成功, 1: 校验失败或无响应
 */
uint8_t dht11_read_data(uint8_t *temp, uint8_t *humi)// 读取一次HT11数据
{
    uint8_t buf[5];
    uint8_t i;

    dht11_reset();// 重置HT11
    if (dht11_check() != 0)
    {
        return 1;
    }

    for (i = 0; i < 5; i++)
    {
        buf[i] = dht11_read_byte();// 读取字节
    }

    if ((uint8_t)(buf[0] + buf[1] + buf[2] + buf[3]) != buf[4])
    {
        return 1;   /* 校验和错误, 丢弃本次数据 */
    }

    *humi = buf[0];
    *temp = buf[2];
    return 0;
}

uint8_t dht11_init(void)
{
    GPIO_InitTypeDef gpio_init = {0};

    DHT11_DQ_GPIO_CLK_ENABLE();

    gpio_init.Pin   = DHT11_DQ_GPIO_PIN;
    gpio_init.Mode  = GPIO_MODE_OUTPUT_OD;
    gpio_init.Pull  = GPIO_PULLUP;
    gpio_init.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(DHT11_DQ_GPIO_PORT, &gpio_init);

    dht11_reset();
    return dht11_check();
}
