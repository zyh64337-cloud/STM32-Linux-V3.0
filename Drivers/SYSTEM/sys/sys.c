#include "./SYSTEM/sys/sys.h"

/**
 * @brief   配置 STM32F103 系统时钟
 *          默认使用外部 8MHz 晶振 (HSE) * 9 = 72MHz;
 *          若外部晶振异常未起振, 自动回退至内部 HSI(8MHz)/2 * 16 = 64MHz, 防止死机
 */
uint8_t sys_stm32_clock_init(uint32_t plln)
{
    RCC_OscInitTypeDef rcc_osc = {0};
    RCC_ClkInitTypeDef rcc_clk = {0};

    rcc_osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    rcc_osc.HSEState       = RCC_HSE_ON;
    rcc_osc.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
    rcc_osc.PLL.PLLState   = RCC_PLL_ON;
    rcc_osc.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
    rcc_osc.PLL.PLLMUL     = plln;

    if (HAL_RCC_OscConfig(&rcc_osc) != HAL_OK)
    {
        /* HSE 起振失败兜底: 改用内部 HSI 倍频至 64MHz */
        rcc_osc.OscillatorType = RCC_OSCILLATORTYPE_HSI;
        rcc_osc.HSIState       = RCC_HSI_ON;
        rcc_osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
        rcc_osc.PLL.PLLState   = RCC_PLL_ON;
        rcc_osc.PLL.PLLSource  = RCC_PLLSOURCE_HSI_DIV2;
        rcc_osc.PLL.PLLMUL     = RCC_PLL_MUL16;
        if (HAL_RCC_OscConfig(&rcc_osc) != HAL_OK)
        {
            return 1;
        }
    }

    rcc_clk.ClockType      = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                             RCC_CLOCKTYPE_PCLK1  | RCC_CLOCKTYPE_PCLK2;
    rcc_clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    rcc_clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    rcc_clk.APB1CLKDivider = RCC_HCLK_DIV2;     /* APB1 最大 36MHz */
    rcc_clk.APB2CLKDivider = RCC_HCLK_DIV1;     /* APB2 最大 72MHz */

    if (HAL_RCC_ClockConfig(&rcc_clk, FLASH_LATENCY_2) != HAL_OK)
    {
        return 1;
    }

    return 0;
}
