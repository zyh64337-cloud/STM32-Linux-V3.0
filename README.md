# 🚀 Smart Edge Gateway V3.0 — 基于 STM32F103C8T6 (FreeRTOS) 与 Linux 多线程的智能边缘网关

![MCU](https://img.shields.io/badge/MCU-STM32F103C8T6-007ACC?style=flat-square)
![RTOS](https://img.shields.io/badge/RTOS-FreeRTOS-2ea44f?style=flat-square)
![OS](https://img.shields.io/badge/Gateway-Linux%20Pthreads-E95420?style=flat-square)
![Language](https://img.shields.io/badge/Language-C99-555555?style=flat-square)
![Build](https://img.shields.io/badge/Keil%20MDK-0%20Error%200%20Warning-brightgreen?style=flat-square)

一个面向资源受限 MCU（**64KB Flash / 20KB SRAM**）与 Linux 边缘端的端到端物联网监控与闭环控制系统。下位机基于 **STM32F103C8T6 + FreeRTOS** 实现多任务数据采集与实时命令执行，上位机基于 **Linux POSIX 多线程** 实现高吞吐无丢包串口采集、滞回边缘计算决策以及零外部依赖的工业级 Web 监控驾驶舱。

---

## 🏗️ 系统全链路架构

```mermaid
flowchart LR
    subgraph Hardware ["感知与执行层"]
        DHT11["DHT11 温湿度 (PA1)"]
        LDR["光敏电阻 AO (PA0/ADC1)"]
        LED["受控外接灯 (PB12) / 心跳灯 (PC13)"]
    end

    subgraph STM32 ["STM32F103C8T6 + FreeRTOS (72MHz)"]
        TS["Task_Sensor (Prio 2)<br/>1.5s 周期采集"] -->|Q_Msg| TU["Task_UART (Prio 3)<br/>M_Uart 互斥锁上报"]
        IRQ["USART1 RXNE 中断<br/>状态机 + ORE 自恢复"] -->|xQueueSendFromISR<br/>Q_Cmd| TC["Task_Cmd (Prio 4)<br/>控灯 + 回执 $ACK"]
    end

    subgraph Linux ["Linux 边缘网关 (POSIX 3 线程)"]
        P["Thread 2: 生产者<br/>高速读串口"] -->|rb_put| RB["线程安全 RingBuffer<br/>Mutex + Cond"]
        RB -->|rb_get| C["Thread 3: 消费者<br/>FSM解包 + 滞回AI + ACK闭环"]
        C <-->|state_lock| GS["全局共享状态 / 60帧历史 / 日志"]
        W["Thread 1: HTTP Web Server (:8080)<br/>JSON API + Canvas 驾驶舱 + CSV导出"] <-->|state_lock| GS
    end

    DHT11 --> TS
    LDR --> TS
    TC --> LED
    TU -- "UART 115200<br/>$ENV,t,h,l# / $ACK,LED,x#" --> P
    C -- "serial_tx_lock<br/>$CMD,LED,1/0#" --> IRQ
    W -- "serial_tx_lock<br/>手动控制指令" --> IRQ
    W <--> Browser["浏览器实时监控驾驶舱"]
```

---

## ✨ V3.0 核心亮点与工程优化

### 💻 Linux 边缘网关端 (`Linux_Gateway/iot_web_gateway_new.c`)
- **经典生产者-消费者异步解耦**：独立生产者线程极速搬运串口原始字节至手写 **RingBuffer**，通过 `pthread_mutex` + `pthread_cond`（`while` 防止虚假唤醒）实现“无数据休眠、有数据唤醒”，统计溢出丢包数确保高频零丢包。
- **全链路线程安全与健壮性**：使用 `state_lock` 保护跨线程共享状态、`serial_tx_lock` 保护 Web 线程与 AI 线程并发写串口、`signal(SIGPIPE, SIG_IGN)` 防止浏览器断连触发进程退出、`send_all()` 循环发送防止大网页截断、`cfmakeraw()` 原始串口模式杜绝流控阻塞。
- **有限状态机 (FSM) + 硬件 `$ACK` 闭环**：逐字节解析 `$ENV,t,h,l#` 与 `$ACK,LED,0/1#`，彻底解决串口粘包/半包，并将 STM32 真实硬件引脚电平同步回前端确认。
- **动态滞回边缘计算**：采用施密特触发防抖区间（默认光照 `< 20` 强制开灯、`> 35` 强制关灯），并支持在网页上通过滑动条实时修改阈值与高温告警值，无需重新编译。
- **零外部依赖工业级 Web 驾驶舱**：内嵌纯原生 HTML5/CSS3/Canvas 界面（离线秒开），支持 **STM32 在线/离线 6 秒看门狗心跳灯**、**近 60 帧温度/湿度/光照三色实时曲线**、**发光灯泡闭环状态**、**实时事件日志终端**以及 **一键导出 Excel 兼容 CSV 报表**。

### 🔌 STM32F103C8T6 下位机端 (`User/` & `Drivers/`)
- **极简裁剪、资源占用极低**：针对 C8T6（64KB Flash / 20KB SRAM）深度裁剪 HAL 模块与 FreeRTOS 内核，实测编译结果 **`0 Error(s), 0 Warning(s)`**，仅占 **15.0 KB Flash** 与 **7.5 KB SRAM**。
- **高可靠串口中断与防交错输出**：
  - 放弃易因忙锁死卡住的 `HAL_UART_Receive_IT`，采用寄存器级 `SR + DR` 读取，自动清除潜在 `ORE` 溢出错误标志，在中断内跑状态机并通过 `xQueueSendFromISR` + `portYIELD_FROM_ISR` 唤醒高优先级控制任务（NVIC 抢占优先级设为 `6 ≥ 5`）。
  - 新增 FreeRTOS 互斥锁 `M_Uart` 保护 `Task_UART` 与 `Task_Cmd` 并发调用 `printf`，彻底杜绝上行帧与回执帧交错。
- **硬件驱动加固**：
  - **时钟兜底**：默认 HSE 8MHz × 9 = 72MHz，外部晶振异常时自动回退内部 HSI 64MHz；
  - **DHT11**：去掉原版 25ms 全局关中断临界区，基于 SysTick 硬件计数器微秒延时 + 校验和严格判错 + 上次有效值兜底；
  - **ADC1 光敏**：配置 12MHz 分频（满足 F1 ≤ 14MHz 上限）+ `HAL_ADCEx_Calibration_Start()` 硬件自校准 + 10 次均值滤波。

---

## 📡 通信协议规范

采用自定义 ASCII 文本帧协议（`$` 帧头，`#` 帧尾），天然防粘包、易调试：

| 方向 | 协议格式 | 示例 | 说明 |
| :--- | :--- | :--- | :--- |
| **上行数据** (STM32 → Linux) | `$ENV,temp,humi,light#` | `$ENV,26,55,48#` | 每 1.5s 上报温度(℃)、湿度(%RH)、光照(0~100) |
| **下行控制** (Linux → STM32) | `$CMD,LED,1#` / `$CMD,LED,0#` | `$CMD,LED,1#` | 幂等显式控制 PB12 外接灯开/关（兼容 `$CMD,LED#` 翻转） |
| **硬件回执** (STM32 → Linux) | `$ACK,LED,state#` | `$ACK,LED,1#` | STM32 执行完毕后回传真实引脚状态，实现闭环确认 |

---

## 📁 项目目录结构

```text
STM32F103C8T6_Clean/
├── README.md                                 # 项目总览与架构文档
├── README_编译与接线细则.md                   # 详细接线表与联调排错指南
├── Linux_Gateway/
│   └── iot_web_gateway_new.c                 # Linux 多线程边缘网关 V3.0 (含完整中文注释与内嵌 Web UI)
├── Projects/MDK-ARM/
│   ├── iot_f103c8t6.uvprojx                  # Keil MDK 5 工程 (直接双击打开即可编译下载)
│   └── iot_f103c8t6.uvoptx                   # 预配置 ST-Link SW 下载与 Reset and Run
├── User/
│   ├── main.c                                # FreeRTOS 三任务 + 队列 + 串口互斥锁
│   ├── FreeRTOSConfig.h                      # 适配 C8T6 的 6KB 堆精简配置
│   ├── stm32f1xx_hal_conf.h                  # 裁剪后的 HAL 库模块配置
│   └── stm32f1xx_it.c / .h                   # Cortex-M3 异常中断
├── Drivers/
│   ├── SYSTEM/                               # sys(72MHz) / delay(SysTick) / usart(中断状态机)
│   ├── BSP/                                  # LED / DHT11 / ADC1 / LSENS
│   ├── CMSIS/                                # startup_stm32f103xb.s & system_stm32f1xx.c
│   └── STM32F1xx_HAL_Driver/                 # 仅保留必需的 13 个官方 HAL .c 文件
└── Middlewares/FreeRTOS/                     # 仅保留最小内核 (list/queue/tasks/heap_4/ARM_CM3 port)
```

---

## 🔌 硬件接线表 (STM32F103C8T6 Blue Pill)

> **安全提醒**：USB-TTL 跳线选 **3.3V**，DHT11 与光敏模块统一接 **3.3V** 供电（避免 5V 烧毁 PA0）；板子 USB 供电时 ST-Link 仅接 `SWDIO / SWCLK / GND`。

| STM32F103C8T6 引脚 | 外接模块引脚 | 功能 |
| :--- | :--- | :--- |
| **PA9** (USART1_TX) | USB-TTL **RXD** | 上行发送 `$ENV` / `$ACK` |
| **PA10** (USART1_RX) | USB-TTL **TXD** | 下行接收 `$CMD` |
| **GND** | USB-TTL **GND** | 必须共地 |
| **PA1** | DHT11 **DATA** | 温湿度单总线 |
| **PA0** (ADC1_IN0) | 光敏模块 **AO** | 光照模拟量输入 |
| **PB12** | 外接 LED 正极(长脚) | 负极串 330Ω~1kΩ 电阻接 GND（网关受控灯） |
| **PC13** | 板载 LED（免接线） | DHT11 采集成功心跳闪灯 |
| **SWDIO / SWCLK / GND** | ST-Link V2 对应引脚 | 程序烧录调试 |

---

## 🚀 快速开始

### 1. 下位机编译与烧录 (Windows + Keil MDK 5)
1. 双击打开 `Projects/MDK-ARM/iot_f103c8t6.uvprojx`（需安装 `Keil.STM32F1xx_DFP` 与 ARM Compiler V5）。
2. 连接 ST-Link V2，点击 **Build (F7)** → **Download (F8)**。

### 2. 上位机编译与运行 (Linux / Ubuntu)
将 USB-TTL 接入 Linux（若使用 VMware 遇到 USB 透传驱动报错，推荐使用 **VMware 物理串口映射**将宿主机 `COMx` 映射为虚拟机免驱串口 `/dev/ttyS0`）：

```bash
cd Linux_Gateway

# 1. 查看串口设备名（如 /dev/ttyUSB0、/dev/ttyACM0 或 /dev/ttyS0），按需修改源码第 16 行 SERIAL_PORT
ls /dev/ttyUSB* /dev/ttyACM* /dev/ttyS0 2>/dev/null

# 2. 编译（链接 POSIX 线程库）
gcc -O2 -o iot_gateway iot_web_gateway_new.c -lpthread

# 3. 运行网关
sudo ./iot_gateway
```

### 3. 访问 Web 监控驾驶舱
打开浏览器访问 `http://<Linux_IP>:8080`（或本机 `http://localhost:8080`）：
- 查看温湿度/光照实时数值、极值、进度条与 60 帧动态趋势曲线；
- 测试 **强制开灯 / 强制关灯 / AI 自动托管** 与 **实时滑块修改滞回阈值**；
- 点击右上角 **⬇ 导出 CSV** 下载历史采集报表。
