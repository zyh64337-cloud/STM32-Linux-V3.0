/**
 * @file    main.c
 * @brief   STM32F103C8T6 智能边缘网关下位机主程序 (基于原F407工程精简重写)
 *
 * 功能说明:
 *   1. Task_Sensor (优先级2): 每1.5s读取 DHT11(PA1) 温湿度 + 光敏传感器(PA0/ADC1_IN0) 光照强度,
 *                             打包写入消息队列 Q_Msg; 读取成功闪烁板载LED0(PC13)。
 *   2. Task_UART   (优先级3): 阻塞等待 Q_Msg, 通过串口1(PA9)上报 "$ENV,温度,湿度,光照#\r\n"。
 *   3. Task_Cmd    (优先级4): 阻塞等待串口中断解析出的命令队列 Q_Cmd,
 *                             响应网关下发的 "$CMD,LED#" 翻转/开关外接LED1(PB12), 并回执 "$ACK,LED,x#\r\n"。
 */

#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/delay/delay.h"
#include "./SYSTEM/usart/usart.h"
#include "./BSP/LED/led.h"
#include "./BSP/DHT11/dht11.h"
#include "./BSP/LSENS/lsens.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <stdio.h>
#include <stdint.h>

/* --- 传感器数据包结构体 (与原F407工程一致) --- */
typedef struct
{
    uint8_t  temp;      /* 温度 (℃) */
    uint8_t  humi;      /* 湿度 (%RH) */
    uint16_t light;     /* 光照强度 (0~100) */
} SensorData_t;

/* --- FreeRTOS 全局句柄 --- */
QueueHandle_t     Q_Msg  = NULL;    /* 传感器数据队列: Task_Sensor -> Task_UART */
QueueHandle_t     Q_Cmd  = NULL;    /* 下行控制命令队列: USART1_IRQHandler -> Task_Cmd */
SemaphoreHandle_t M_Uart = NULL;    /* 串口发送互斥锁: 防止多任务printf输出混叠 */

TaskHandle_t Task_Sensor_Handler = NULL;
TaskHandle_t Task_UART_Handler   = NULL;
TaskHandle_t Task_Cmd_Handler    = NULL;

/**
 * @brief   传感器采集任务 (优先级2)
 */
void Task_Sensor(void *pvParameters)
{
    (void)pvParameters;
    SensorData_t data;
    uint8_t temperature = 0, humidity = 0;
    uint8_t light_value = 0;

    /* 保存上一次有效温湿度, 防止单次单总线校验失败导致页面跳0 */
    static uint8_t last_temp = 0;
    static uint8_t last_humi = 0;

    while (1)
    {
        if (dht11_read_data(&temperature, &humidity) == 0)
        {
            last_temp = temperature;
            last_humi = humidity;

            /* 板载PC13闪灯50ms, 直观指示DHT11工作正常 */
            LED0(1);// 点亮LED0
            vTaskDelay(pdMS_TO_TICKS(50));
            LED0(0);// 熄灭LED0
        }

        light_value = lsens_get_val();// 获取LSENS数据

        data.temp  = last_temp;
        data.humi  = last_humi;
        data.light = light_value;

        xQueueSend(Q_Msg, &data, pdMS_TO_TICKS(10));// 发送数据到消息队列, 阻塞10ms等待队列可用

        vTaskDelay(pdMS_TO_TICKS(1500));
    }
}

/**
 * @brief   串口数据上报任务 (优先级3)
 */
void Task_UART(void *pvParameters)
{
    (void)pvParameters;
    SensorData_t rcv_data;

    while (1)
    {
        if (xQueueReceive(Q_Msg, &rcv_data, portMAX_DELAY) == pdTRUE)// 从消息队列接收数据
        {
            if (xSemaphoreTake(M_Uart, portMAX_DELAY) == pdTRUE)// 获取串口发送互斥锁
            {
                printf("$ENV,%d,%d,%d#\r\n", rcv_data.temp, rcv_data.humi, rcv_data.light);// 发送数据到串口
                xSemaphoreGive(M_Uart);// 释放串口发送互斥锁
            }
        }
    }
}

/**
 * @brief   下行命令执行任务 (优先级4, 最高实时响应)
 */
void Task_Cmd(void *pvParameters)// 下行命令执行任务
{
    (void)pvParameters;
    uint8_t cmd = 0;

    while (1)
    {
        if (xQueueReceive(Q_Cmd, &cmd, portMAX_DELAY) == pdTRUE)// 从命令队列接收数据
        {
            uint8_t led_state = 0;

            if (cmd == LED_CMD_ON)// 打开LED1
            {
                LED1(1);
                led_state = 1;
            }
            else if (cmd == LED_CMD_OFF)
            {
                LED1(0);
                led_state = 0;
            }
            else if (cmd == LED_CMD_TOGGLE)
            {
                LED1_TOGGLE();// 切换LED1状态
                led_state = LED1_READ();
            }
            else
            {
                continue;
            }

            if (xSemaphoreTake(M_Uart, portMAX_DELAY) == pdTRUE)// 获取串口发送互斥锁
            {
                printf("$ACK,LED,%d#\r\n", led_state);// 发送数据到串口
                xSemaphoreGive(M_Uart);// 释放串口发送互斥锁    
            }
        }
    }
}

int main(void)
{
    HAL_Init();
    /* FreeRTOS 强制要求 Cortex-M 使用组4 (全4位抢占优先级, 0位子优先级) */
    HAL_NVIC_SetPriorityGrouping(NVIC_PRIORITYGROUP_4);

    sys_stm32_clock_init(RCC_PLL_MUL9);     /* 8MHz * 9 = 72MHz */
    delay_init(72);                         /* 72MHz SysTick 延时初始化 */
    usart_init(115200);                     /* 串口1: PA9(TX)/PA10(RX), 115200 8N1 */
    led_init();                             /* LED0(PC13) + LED1(PB12) */
    dht11_init();                           /* DHT11(PA1) */
    lsens_init();                           /* 光敏传感器(PA0 / ADC1_IN0) */

    printf("System Init OK...\r\n");

    /* 先创建队列和互斥锁, 再使能任务调度 */
    Q_Msg  = xQueueCreate(5, sizeof(SensorData_t));
    Q_Cmd  = xQueueCreate(5, sizeof(uint8_t));
    M_Uart = xSemaphoreCreateMutex();

    xTaskCreate(Task_Sensor, "Sensor", 128, NULL, 2, &Task_Sensor_Handler);
    xTaskCreate(Task_UART,   "UART",   256, NULL, 3, &Task_UART_Handler);
    xTaskCreate(Task_Cmd,    "Cmd",    256, NULL, 4, &Task_Cmd_Handler);

    vTaskStartScheduler();

    while (1)
    {
    }
}
