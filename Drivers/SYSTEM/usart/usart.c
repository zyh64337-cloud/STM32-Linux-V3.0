/**
 * @file    usart.c
 * @brief   STM32F103C8T6 串口1驱动
 *          1. 自动兼容 Keil 勾选/不勾选 Use MicroLIB, 同时支持编译器 AC5 / AC6 的 printf 重定向
 *          2. 寄存器级 RXNE 中断接收 + ORE 溢出自恢复, 彻底杜绝 HAL_UART_Receive_IT 忙锁死问题
 *          3. 内置 "$...#" 协议帧有限状态机, 收到网关 "$CMD,LED#" 通过队列唤醒 Task_Cmd
 */

#include "./SYSTEM/usart/usart.h"
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

extern QueueHandle_t Q_Cmd;
UART_HandleTypeDef g_uart1_handle;

/* ==================== printf 重定向 (自动兼容 MicroLIB 与标准库) ==================== */
#ifndef __MICROLIB
#if (__ARMCC_VERSION >= 6010050)
__asm(".global __use_no_semihosting\n\t");
__asm(".global __ARM_use_no_argv\n\t");
#else
#pragma import(__use_no_semihosting)
struct __FILE
{
    int handle;
};
#endif

FILE __stdout;

void _sys_exit(int x)
{
    (void)x;
}

int _ttywrch(int ch)
{
    (void)ch;
    return ch;
}

char *_sys_command_string(char *cmd, int len)
{
    (void)cmd;
    (void)len;
    return NULL;
}
#endif /* __MICROLIB */

int fputc(int ch, FILE *f)
{
    (void)f;
    while ((USART_UX->SR & USART_SR_TC) == 0);
    USART_UX->DR = (uint8_t)ch;
    return ch;
}

/* ==================== 下行 "$CMD,...#" 命令帧状态机 ==================== */
static struct
{
    uint8_t state;      /* 0: 等待帧头 '$', 1: 接收帧体直到 '#' */
    uint8_t idx;
    char    buf[32];
} s_cmd_fsm = {0, 0, {0}};

static void usart_dispatch_cmd(const char *frame)// 分发命令帧
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    uint8_t cmd;

    /* 兼容 Linux 网关发送的 "$CMD,LED#" (翻转) 以及扩展显式命令 "$CMD,LED,1#" / "$CMD,LED,0#" */
    if (strncmp(frame, "CMD,LED", 7) == 0)// 检查是否是 LED 命令
    {
        if (frame[7] == ',')
        {
            cmd = (frame[8] == '1') ? LED_CMD_ON : LED_CMD_OFF;// 解析 LED 命令参数
        }
        else
        {
            cmd = LED_CMD_TOGGLE;// 解析 LED 命令参数
        }

        if (Q_Cmd != NULL)
        {
            xQueueSendFromISR(Q_Cmd, &cmd, &xHigherPriorityTaskWoken);// 发送命令到队列
            portYIELD_FROM_ISR(xHigherPriorityTaskWoken);// 发送命令到队列唤醒 Task_Cmd
        }
    }
}

static void usart_feed_byte(uint8_t ch)// 喂送字节到命令帧状态机
{
    if (s_cmd_fsm.state == 0)
    {
        if (ch == '$')
        {
            s_cmd_fsm.state = 1;
            s_cmd_fsm.idx   = 0;
        }
    }
    else
    {
        if (ch == '#')
        {
            s_cmd_fsm.state = 0;
            s_cmd_fsm.buf[s_cmd_fsm.idx] = '\0';
            usart_dispatch_cmd(s_cmd_fsm.buf);
        }
        else if (ch == '$')
        {
            s_cmd_fsm.idx = 0;  /* 遇到新帧头, 重新开始计字节 */
        }
        else if (s_cmd_fsm.idx < sizeof(s_cmd_fsm.buf) - 1)
        {
            s_cmd_fsm.buf[s_cmd_fsm.idx++] = (char)ch;
        }
    }
}

/* ==================== 串口1硬件初始化与中断服务函数 ==================== */
void usart_init(uint32_t baudrate)
{
    g_uart1_handle.Instance          = USART_UX;
    g_uart1_handle.Init.BaudRate     = baudrate;
    g_uart1_handle.Init.WordLength   = UART_WORDLENGTH_8B;
    g_uart1_handle.Init.StopBits     = UART_STOPBITS_1;
    g_uart1_handle.Init.Parity       = UART_PARITY_NONE;
    g_uart1_handle.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    g_uart1_handle.Init.Mode         = UART_MODE_TX_RX;
    HAL_UART_Init(&g_uart1_handle);

    /* 开启 RXNE 接收非空中断 */
    __HAL_UART_ENABLE_IT(&g_uart1_handle, UART_IT_RXNE);
}

void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio_init = {0};

    if (huart->Instance == USART_UX)
    {
        USART_UX_CLK_ENABLE();
        USART_TX_GPIO_CLK_ENABLE();
        USART_RX_GPIO_CLK_ENABLE();

        /* PA9 -> USART1_TX: 复用推挽输出 (F103无Alternate字段) */
        gpio_init.Pin   = USART_TX_GPIO_PIN;
        gpio_init.Mode  = GPIO_MODE_AF_PP;
        gpio_init.Speed = GPIO_SPEED_FREQ_HIGH;
        HAL_GPIO_Init(USART_TX_GPIO_PORT, &gpio_init);

        /* PA10 -> USART1_RX: 上拉输入 */
        gpio_init.Pin   = USART_RX_GPIO_PIN;
        gpio_init.Mode  = GPIO_MODE_INPUT;
        gpio_init.Pull  = GPIO_PULLUP;
        HAL_GPIO_Init(USART_RX_GPIO_PORT, &gpio_init);

        /* 抢占优先级设为 6 (>= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY=5), 允许调用 FromISR */
        HAL_NVIC_SetPriority(USART_UX_IRQn, 6, 0);
        HAL_NVIC_EnableIRQ(USART_UX_IRQn);
    }
}

void USART1_IRQHandler(void)
{
    /* 先读SR再读DR: 既取出接收字节, 又自动清除可能出现的 ORE 溢出错误标志 */
    uint32_t sr = USART_UX->SR;
    if (sr & (USART_SR_RXNE | USART_SR_ORE))
    {
        uint8_t ch = (uint8_t)(USART_UX->DR & 0xFFU);
        if (sr & USART_SR_RXNE)
        {
            usart_feed_byte(ch);
        }
    }
}
