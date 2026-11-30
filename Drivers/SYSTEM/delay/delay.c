#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/delay/delay.h"

#if SYS_SUPPORT_OS
#include "FreeRTOS.h"
#include "task.h"
extern void xPortSysTickHandler(void);
#endif

static uint32_t g_fac_us = 72;

#if SYS_SUPPORT_OS
/**
 * @brief   SysTick 中断服务函数: 同时驱动 HAL 时基与 FreeRTOS 任务节拍
 */
void SysTick_Handler(void)
{
    HAL_IncTick();
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
    {
        xPortSysTickHandler();
    }
}
#endif

/**
 * @brief   初始化 SysTick 微秒延时基准
 */
void delay_init(uint16_t sysclk)
{
    uint32_t reload;
    (void)sysclk;

    HAL_SYSTICK_CLKSourceConfig(SYSTICK_CLKSOURCE_HCLK);
    /* 直接根据实际内核主频计算1us节拍数, 兼容72MHz(HSE)与64MHz(HSI兜底) */
    g_fac_us = SystemCoreClock / 1000000U;

#if SYS_SUPPORT_OS
    reload = SystemCoreClock / configTICK_RATE_HZ;
    SysTick->CTRL |= SysTick_CTRL_TICKINT_Msk;
    SysTick->LOAD  = reload - 1U;
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
#endif
}

/**
 * @brief   微秒级精确延时 (轮询 SysTick 硬件递减计数器, 不关中断)
 */
void delay_us(uint32_t nus)
{
    uint32_t ticks = nus * g_fac_us;
    uint32_t reload = SysTick->LOAD;
    uint32_t told = SysTick->VAL;
    uint32_t tnow, tcnt = 0;

    while (1)
    {
        tnow = SysTick->VAL;
        if (tnow != told)
        {
            if (tnow < told)
            {
                tcnt += told - tnow;
            }
            else
            {
                tcnt += reload - tnow + told;
            }
            told = tnow;
            if (tcnt >= ticks)
            {
                break;
            }
        }
    }
}

/**
 * @brief   毫秒级硬件延时 (供驱动短时序使用; 任务内长延时请用 vTaskDelay)
 */
void delay_ms(uint16_t nms)
{
    uint16_t i;
    for (i = 0; i < nms; i++)
    {
        delay_us(1000);
    }
}
