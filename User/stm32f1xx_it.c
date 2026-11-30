#include "stm32f1xx_it.h"
#include "./SYSTEM/sys/sys.h"

void NMI_Handler(void) {}

void HardFault_Handler(void)
{
    while (1) {}
}

void MemManage_Handler(void)
{
    while (1) {}
}

void BusFault_Handler(void)
{
    while (1) {}
}

void UsageFault_Handler(void)
{
    while (1) {}
}

void DebugMon_Handler(void) {}

/* 注意:
 * 1. SVC_Handler 和 PendSV_Handler 由 FreeRTOS 的 port.c 接管 (见 FreeRTOSConfig.h)
 * 2. SysTick_Handler 由 Drivers/SYSTEM/delay/delay.c 接管
 * 3. USART1_IRQHandler 由 Drivers/SYSTEM/usart/usart.c 接管
 */
