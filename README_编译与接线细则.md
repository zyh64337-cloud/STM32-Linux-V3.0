# STM32F103C8T6 智能边缘网关 —— 精简重写版（编译与运行全指南）

本目录 `STM32F103C8T6_Clean/` 是以原版 F407 工程为唯一基准，**从零重写并极简裁剪**的 `STM32F103C8T6` 完整工程源码（砍掉了原工程无用的 LCD、SRAM、MALLOC、KEY、BEEP、freertos_demo 等全部冗余文件）。

---

## 一、本目录已包含的全部源码清单（共 13 个 `.c` 文件）

这些文件我已经全部写好并放在本目录内：

| Keil 分组建议 | 文件路径（相对本目录） | 功能说明 |
| :--- | :--- | :--- |
| **User** | `User/main.c` | FreeRTOS 三任务（采集 / 串口上报 / 下行控制）+ 串口互斥锁 |
| **User** | `User/stm32f1xx_it.c` | Cortex-M3 基础异常中断 |
| *(头文件，不加分组)* | `User/FreeRTOSConfig.h`<br>`User/stm32f1xx_hal_conf.h`<br>`User/stm32f1xx_it.h` | FreeRTOS 配置（6KB 堆）+ HAL 模块裁剪配置 |
| **Drivers/SYSTEM** | `Drivers/SYSTEM/sys/sys.c` | 72MHz 时钟初始化（含外部晶振异常自动切内部 HSI 兜底） |
| **Drivers/SYSTEM** | `Drivers/SYSTEM/delay/delay.c` | SysTick 节拍与微秒级精确延时 |
| **Drivers/SYSTEM** | `Drivers/SYSTEM/usart/usart.c` | 串口1 `printf` 重定向 + RXNE 中断 + `$CMD,LED#` 状态机 |
| **Drivers/BSP** | `Drivers/BSP/LED/led.c` | PC13 板载心跳灯 + PB12 网关受控灯 |
| **Drivers/BSP** | `Drivers/BSP/DHT11/dht11.c` | PA1 DHT11 单总线温湿度驱动（含校验和判断） |
| **Drivers/BSP** | `Drivers/BSP/ADC/adc.c` | ADC1 驱动（12MHz 分频 + F1 硬件校准） |
| **Drivers/BSP** | `Drivers/BSP/LSENS/lsens.c` | PA0（ADC1_IN0）光敏采集（10 次均值滤波） |
| **Middlewares/FreeRTOS** | `Middlewares/FreeRTOS/list.c`<br>`Middlewares/FreeRTOS/queue.c`<br>`Middlewares/FreeRTOS/tasks.c`<br>`Middlewares/FreeRTOS/portable/MemMang/heap_4.c`<br>`Middlewares/FreeRTOS/portable/RVDS/ARM_CM3/port.c` | 最小裁剪后的 FreeRTOS 内核（仅需这 5 个文件） |
| *(Linux 上位机)* | `Linux_Gateway/iot_web_gateway_new.c` | Linux 多线程边缘网关 + Web 监控服务 |

---

## 二、一秒上手：直接打开 Keil 工程编译与烧录

我已经把你电脑里的 ST 官方 F1xx HAL 库、CMSIS 启动文件全部整理进本目录，并生成好了完整的 Keil 工程：

1. 直接双击打开 **`Projects/MDK-ARM/iot_f103c8t6.uvprojx`**（和原 F407 工程一样，无需自己建工程或添文件）。
2. 所有芯片型号（`STM32F103C8`）、宏定义、头文件路径、AC5 编译器、ST-Link SW 下载与 `Reset and Run` 均已预先配好。
3. 点击 Keil 左上角 **Build (F7)** 编译，插上 ST-Link 点击 **Download (F8)** 即可直接烧录进板子运行！

*(附：本工程 `Drivers/CMSIS` 与 `Drivers/STM32F1xx_HAL_Driver` 仅保留了编译必需的 `startup_stm32f103xb.s`、`system_stm32f1xx.c` 及 13 个 HAL `.c` 文件，无任何多余垃圾文件。)*

---

## 三、STM32F103C8T6 硬件接线表

> **安全提醒**：
> 1. USB-TTL 跳线帽必须插在 **3.3V**；DHT11 和光敏模块 VCC 也统一接 **3.3V**（光敏模块接 5V 可能导致 AO 输出超过 3.3V 损坏 PA0）。
> 2. 板子插了 USB 线供电时，ST-Link **不要接 3.3V 引脚**，只接 `SWDIO`、`SWCLK`、`GND` 三根线即可。

| C8T6 引脚 | 外接模块引脚 | 用途说明 |
| :--- | :--- | :--- |
| **PA9** | USB-TTL 的 **RXD** | 串口发送（STM32 上报 `$ENV,t,h,l#`） |
| **PA10** | USB-TTL 的 **TXD** | 串口接收（网关下发 `$CMD,LED#`） |
| **GND** | USB-TTL 的 **GND** | **必须共地** |
| **PA1** | DHT11 模块 **DATA / OUT** | 温湿度单总线（3 针小板自带上拉电阻） |
| **PA0** | 光敏电阻模块 **AO** | 光照模拟量输入（4 针模块接 AO，DO 悬空不接） |
| **PB12** | 外接 LED **长脚（正极）** | 网关远程/自动控制的灯；LED 短脚串 330Ω~1kΩ 电阻接 GND |
| **PC13** | *（无需接线，板载 LED）* | 每 1.5s 读到 DHT11 数据自动闪一下 |
| **3.3V / GND** | DHT11 和光敏的 **VCC / GND** | 传感器 3.3V 供电 |
| **SWDIO / SWCLK / GND** | ST-Link V2 对应引脚 | 侧边 4 针调试排针烧录程序 |

---

## 四、分步上电测试与 Linux 网关联调

### 第 1 步：Windows 串口助手单独验证板子
1. 将 USB-TTL 插到电脑，打开串口助手，选择对应 COM 口，设置波特率 **`115200`**，数据位 `8`，停止位 `1`，无校验。
2. 按一下板子上的复位键（RESET），串口应输出：
   ```text
   System Init OK...
   $ENV,26,55,48#
   $ENV,26,55,47#
   ```
   - **没接传感器也能跑**：不接 DHT11 时前两个数为 `0,0`；把 `PA0` 用杜邦线碰一下 `GND` 光照变 `100`（或 `0`），碰 `3.3V` 变另一端，说明 ADC 正常。
   - **检查光敏方向**：用手捂住光敏头，观察第 3 个数字。**要求：越暗数字越小**。如果捂住后数字反而变大（接近 100），打开 `Drivers/BSP/LSENS/lsens.c` 最后一行，把 `return (uint8_t)(100 - val);` 改为 `return (uint8_t)val;` 重新下载即可。
3. 在串口助手发送区输入 `$CMD,LED#` 点击发送（不勾选发送新行也可）：
   - 外接在 `PB12` 的 LED 立即亮/灭翻转，同时串口收到回执 `$ACK,LED,1#` 或 `$ACK,LED,0#`。

### 第 2 步：连接 Linux 网关打开 V3.0 驾驶舱
1. 将 USB-TTL 连接到你的 Linux 环境：
   - **推荐（最稳免驱）**：保持 USB-TTL 插在 Windows（如 `COM5`），关闭 Windows 串口助手；关机 Ubuntu → VMware 虚拟机设置 → 添加 **串行端口 → 使用物理串行端口 → COM5** → 开机后 Ubuntu 内直接使用 `/dev/ttyS0`。
   - **或 USB 透传**：VMware 菜单 `虚拟机 → 可移动设备 → USB-TTL → 连接`，Ubuntu 内识别为 `/dev/ttyUSB0` 或 `/dev/ttyACM0`。
2. 在 Linux 终端进入 `Linux_Gateway` 目录，执行：
   ```bash
   # 查看识别到的串口名（/dev/ttyS0、/dev/ttyUSB0 或 /dev/ttyACM0）
   ls /dev/ttyUSB* /dev/ttyACM* /dev/ttyS0 2>/dev/null

   # 若不是 /dev/ttyUSB0，修改 iot_web_gateway_new.c 第 16 行的 SERIAL_PORT 宏
   gcc -O2 -o iot_gateway iot_web_gateway_new.c -lpthread
   sudo ./iot_gateway
   ```
3. 终端会打印：
   ```text
   ✅ [Serial] 串口连接成功: /dev/ttyS0
   🌐 [Web] 驾驶舱服务已启动: Port 8080
   📥 [ENV] T:26℃ H:55% L:48Lx
   ```
4. 打开浏览器访问 `http://<你的Linux_IP>:8080`：
   - 顶部实时显示 **STM32 在线呼吸灯、收包/丢包计数、运行时长** 及 **⬇ 导出 CSV**；
   - 中间实时绘制 **最近 60 帧温度/湿度/光照三色折线图**；
   - 点击 **☀️ 强制开灯 / 🌙 强制关灯**：下发显式指令 `$CMD,LED,1#` / `$CMD,LED,0#`，PB12 灯动作后网页显示 **✅ 已收到 STM32 `$ACK` 硬件闭环确认**；
   - 点击 **🤖 AI 托管** 并拖动 3 个滑动条点击 **💾 应用策略到边缘网关**，可实时修改天黑开灯、天亮关灯和高温告警阈值。
