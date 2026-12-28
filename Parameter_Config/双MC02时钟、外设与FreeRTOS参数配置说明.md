# 双 MC02 时钟、外设与 FreeRTOS 参数配置说明

## 一、目录结构与调用逻辑

`Parameter_Config/` 集中保存两块达妙 MC02 共用的配置。重新建工程时按第二节从上到下设置，重新生成代码时用第三节核对。这里只保留这一份说明，CubeIDE 始终打开工程根目录的 [RM2027_Heavy.ioc](../RM2027_Heavy.ioc)。

**2026-12-27 接入记录**　正式双板和两个只读专项均由 FreeRTOS 的 `defaultTask` 运行板级服务。主机回归和两套构建已通过，真实任务周期、堆栈余量与串口连续性待上板确认。见[任务与故障定位](#runtime)。

| 需要查什么 | 配置入口 | 生成后看哪里 |
| --- | --- | --- |
| [工程与时钟](#base) | Project Manager、RCC、Clock Configuration、SYS | [main.c](../Core/Src/main.c)、[HAL 配置](../Core/Inc/stm32h7xx_hal_conf.h) |
| [三路 CAN](#can) | Connectivity → FDCAN1 / 2 / 3 | [fdcan.c](../Core/Src/fdcan.c)、[收发驱动](../Data_Transmit/Mc02CanBus.c) |
| [串口与 DMA](#uart) | USART1、UART5 → DMA Settings | [usart.c](../Core/Src/usart.c)、[dma.c](../Core/Src/dma.c) |
| [IMU 与加热](#imu) | SPI2、GPIO、TIM3 | [spi.c](../Core/Src/spi.c)、[gpio.c](../Core/Src/gpio.c)、[tim.c](../Core/Src/tim.c) |
| [FreeRTOS](#rtos) | Middleware → FREERTOS | [FreeRTOSConfig.h](../Core/Inc/FreeRTOSConfig.h)、[freertos.c](../Core/Src/freertos.c) |
| [中断优先级](#nvic) | System Core → NVIC | [中断入口](../Core/Src/stm32h7xx_it.c)、[TIM6 时基](../Core/Src/stm32h7xx_hal_timebase_tim.c) |
| [板间、四轮与温控参数](#software) | 自有源码及测试目录 | 第 2.7 节列出对应源文件和验证范围 |
| [构建与生成检查](#check) | CubeIDE、PlatformIO | [.cproject](../.cproject)、[platformio.ini](../platformio.ini) |

```mermaid
flowchart TD
    A[MPU 和 HAL 初始化] --> B[系统时钟与外设初始化]
    B --> C[HeavyBoard_Init 绑定三路 CAN 句柄]
    C --> D[osKernelInitialize]
    D --> E[MX_FREERTOS_Init 创建 defaultTask]
    E --> F[osKernelStart]
    F -->|启动成功| G[StartDefaultTask]
    G --> P[HeavyBoard_Poll 完成一轮板级服务]
    P --> S[更新计数并按秒采样余量]
    S --> T[osDelay 等待一个节拍]
    T -->|重新得到运行机会| P
    F -.->|意外返回| H[Error_Handler]
    T -.->|延时失败| H
```

表中 **已生成** 表示能在本次配置或生成代码里查到。**专项** 表示只有选中对应测试才使用。**待实测** 表示仍需板端确认。修改参数时保留日期、旧值、新值、修改原因和验证范围，尤其要区分 CubeIDE 填写值、代码计算值及实板读数。

## 二、配置入口、作用与参数

<a id="base"></a>

### 2.1 工程、时钟与系统时基

1. 在 CubeIDE 1.19.0 打开本工程，双击根目录的 `.ioc`。如从头新建，选择 `STM32H723VGT6`，封装 LQFP100。当前生成器为 CubeMX 6.15.0，固件包为 STM32Cube FW_H7 V1.12.1。
2. 在 `System Core → RCC` 选择 HSE 的 Crystal/Ceramic Resonator，保留 PH0、PH1。调试选择 Serial Wire，PA13 为 SWDIO，PA14 为 SWCLK。
3. 在 `Clock Configuration` 先填外部晶振频率，再设置 PLL1 和总线分频。右侧频率用于复核。
4. 在 `System Core → SYS → Timebase Source` 选择 TIM6。让 CubeMX 生成 HAL 时基文件，无需为 TIM6 分配引脚或再建一个普通定时器。

| 参数 | 选择或填写 | 应得到的结果 |
| --- | --- | --- |
| HSE、PLL Source | 24 MHz、HSE | `HSE_VALUE = 24000000` Hz |
| PLL1 M / N / P / Q / R | 2 / 40 / 1 / 6 / 2，FRACN = 0 | VCO 480 MHz，P、Q、R 分别为 480、80、240 MHz |
| SYSCLK Source、系统分频 | PLL1P、/1 | CPU 480 MHz |
| AHB Prescaler | /2 | HCLK 240 MHz |
| APB1、APB2、APB3、APB4 | 各 /2 | 四路 PCLK 各 120 MHz，TIM3、TIM6 输入 240 MHz |
| FDCAN、SPI123 时钟源 | PLL1Q | 各 80 MHz |
| USART1、UART5 时钟源 | D2PCLK2、D2PCLK1 | 各 120 MHz |
| 供电、稳压、Flash 延时 | LDO、Voltage Scale 0、3 WS | 对照 `SystemClock_Config()` |
| Cortex-M7 MPU | 保留生成的默认保护配置 | 区域 0，基址 0，4 GB，子区禁用掩码 0x87，禁止访问与执行，特权默认映射 |

| 计时来源 | 当前用途 | 核对方法 |
| --- | --- | --- |
| SysTick | FreeRTOS 调度 | 1000 Hz，每个 tick 为 1 ms |
| TIM6 | HAL 毫秒计时 | 系统时钟配置完成后，PSC = 239、ARR = 999。两项由 HAL 时基代码计算 |
| DWT CYCCNT | CAN 微秒时间戳 | [Mc02CanBus.c](../Data_Transmit/Mc02CanBus.c) 中 `MC02_CPU_MHZ = 480`，主频改变时同步核对 |
| TIM3 CH4 | IMU 加热 PWM | 独立于 TIM6，初始比较值为 0 |

<a id="can"></a>

### 2.2 三路 FDCAN

在 `Pinout & Configuration → Connectivity` 依次启用 FDCAN1、FDCAN2、FDCAN3，选择 Activate。先核对引脚，再逐路填写 Parameter Settings。三路 GPIO 均为复用推挽、No pull、Low。

| 外设 | RX | TX | 复用 | Message RAM Offset（32 位字） | 设备用途 |
| --- | --- | --- | --- | ---: | --- |
| FDCAN1 | PD0 | PD1 | AF9 | 0 | 板1四轮，板2双摩擦轮 |
| FDCAN2 | PB5 | PB6 | AF9 | 853 | 板1履带和后腿，板2龙门架、Pitch 和自锁 |
| FDCAN3 | PD12 | PD13 | AF5 | 1706 | 两块板的 CAN3 直连 |

板2设备分配沿用[交接记录](../Communication/重装交接1225.md)，仍待实接核对。三路共用消息 RAM，偏移为各自的起始位置。改变 FIFO 深度或元素大小时重新检查相邻区域是否重叠。

| Parameter Settings | 三路共用值 |
| --- | --- |
| Frame Format、Mode | Classic CAN、Normal |
| Auto Retransmission、Transmit Pause、Protocol Exception | 全部 Disable |
| Nominal Prescaler、Nominal Sync Jump Width | 1、20 |
| Nominal Time Seg1、Nominal Time Seg2 | 59、20 |
| Data Prescaler、Data Sync Jump Width、Data Time Seg1、Data Time Seg2 | 均为 1，经典帧使用 Nominal 参数 |
| Standard Filters Nbr、Extended Filters Nbr | 1、0 |
| Rx FIFO0 Elements、Rx FIFO1 Elements、Rx Buffers | 16、0、0 |
| Tx Events、Tx Buffers、Tx FIFO/Queue Elements | 8、0、8 |
| Tx FIFO/Queue Mode | FIFO |
| Rx FIFO0、Rx FIFO1、Rx Buffer、Tx Element Size | 均为 8 Bytes |

每位共 `1 + 59 + 20 = 80` 个时间量子。位速率为 `80 MHz ÷ 1 ÷ 80 = 1 Mbit/s`，采样点为 `(1 + 59) ÷ 80 = 75%`。三路均应显示 1000000 bit/s。

<a id="uart"></a>

### 2.3 USART1、UART5 与接收 DMA

两路都在 `Connectivity` 选择 Asynchronous。保持下表整组引脚映射，GPIO 均为复用推挽、No pull、Low。

| 参数 | USART1 调试串口 | UART5 遥控接收 |
| --- | --- | --- |
| TX / RX | PA9 / PA10，AF7 | PC12 / PD2，AF8 |
| Baud Rate | 115200 bit/s | 100000 bit/s |
| Word Length、Parity、Stop Bits | 8 Bits、None、1 | 9 Bits、Even、2 |
| Data Direction | Receive and Transmit | Receive Only |
| Hardware Flow Control | None | None |
| Oversampling、Clock Prescaler | 16、/1 | 16、/1 |
| One Bit Sampling、FIFO Mode | 均关闭 | 均关闭 |
| TX / RX FIFO Threshold | 均为 1/8 | 均为 1/8 |

UART5 的 9 位字长包含 1 位偶校验，实际数据格式为 **8E2**。CubeMX 引脚图上仍保留 PC12 的 TX 复用，接收数据走 PD2。单独改动其中一个引脚后若模式失能，先恢复这对映射，再检查 `huart5.Init.Mode = UART_MODE_RX`。串口监视器查看诊断时使用 USART1 的 **115200 8N1**。

2026-12-27 已确认 DAP 串口沿用四轮联检时的 USART1（PA9 / PA10）。板1正式镜像的 `IMU`、`RC` 和 `B1LINK` 都从该口输出。电脑端设备路径以 `pio device list` 本次枚举为准。

进入 `UART5 → DMA Settings → Add`，只增加一条接收请求。

| 参数 | 当前值 |
| --- | --- |
| Request、Stream | UART5_RX、DMA1 Stream1 |
| Direction、Mode、Priority | Peripheral to Memory、Circular、Low |
| Peripheral Increment、Memory Increment | Disable、Enable |
| Peripheral / Memory Data Width | Byte / Byte |
| FIFO、DMAMUX 同步、事件 | 均关闭 |

DMA 的 Low 是搬运优先级，NVIC 的 5 是 CPU 响应中断的优先级。板1正式固件使用 [UART5 接收驱动](../Data_Transmit/Uart5_Receive.c) 和 [ET08 解码](../RC_Control_Computation/遥控器接收与解码结构、接口与实现说明.md)。参数以当前 `.ioc` 和 `Core/Src/usart.c` 的生成值为准。

| 项目 | 当前值与核对方法 |
| --- | --- |
| 接收机 | 天地飞 ET08 + RF206S，标准 SBUS，每帧 25 字节，超时 200 ms，板1每 500 ms 报告 |
| 接收模式 | 当前使用 256 字节循环缓冲区。DMA 写满后自动从头继续写，串口空闲时保持接收 |
| 配置与核对 | `Connectivity → UART5 → DMA Settings → UART5_RX → Mode → Circular`。保留原字节宽度、NVIC 和引脚，重新生成后核对 `hdma_uart5_rx.Init.Mode = DMA_CIRCULAR`，运行时应显示 `dma=circular` |
| 极性 | 沿用官方例程的 PD2 接收及当前无额外 RX 反相设置。若 `errors` 持续增加，核对接收机输出模式、接线与实际波形极性后再决定是否反相 |
| 验证范围 | 两种模式均有主机回归。当前板1正式固件使用 Circular，接收机实测、拨杆标定与断流行为待核对 |

<a id="imu"></a>

### 2.4 BMI088、SPI2 与 TIM3 加热

进入 `Connectivity → SPI2`，选择 Full-Duplex Master。片选由两个 GPIO 控制。

| 引脚 | Signal / User Label | GPIO 参数 | 作用 |
| --- | --- | --- | --- |
| PB13 | SPI2_SCK | AF5、推挽、No pull、Very High | 时钟 |
| PC1 | SPI2_MOSI | AF5、推挽、No pull、Very High | 主控发出数据 |
| PC2_C | SPI2_MISO | AF5、推挽、No pull、Very High | 主控接收数据 |
| PC0 | GPIO_Output / ACC_CS | 初始 High、推挽、No pull、Very High | 拉低选中加速度计 |
| PC3_C | GPIO_Output / GYRO_CS | 初始 High、推挽、No pull、Very High | 拉低选中陀螺仪 |
| PB1 | TIM3_CH4 | AF2、推挽、No pull、Low | 加热 PWM |

两条片选在空闲时都保持高电平。一次只拉低目标器件的片选，事务结束或读取失败都要拉高。GPIO 的 High 表示初始电平，Very High 表示输出边沿速度。CubeMX 显示 PC3_C，生成代码使用 GPIOC 的第 3 脚，并在 `MX_GPIO_Init()` 中闭合 PC3 模拟开关。

| SPI2 参数 | 当前值 |
| --- | --- |
| Direction、Data Size、First Bit | 2 Lines、8 Bits、MSB First |
| CPOL、CPHA | High、2 Edge，即 Mode 3 |
| Prescaler | 16，时钟为 80 MHz ÷ 16 = 5 MHz |
| NSS、NSS Polarity、NSS Pulse | Software、Low、Enabled，实际片选由 GPIO 操作 |
| FIFO Threshold、TI Mode、CRC Calculation | 1 Data、Disabled、Disabled |
| Master SS Idleness、Inter-Data Idleness | 均 0 Cycle |
| Receiver Auto Suspend、Keep IO State、IO Swap | 均关闭 |

进入 `Timers → TIM3`，Clock Source 选 Internal Clock，Channel 4 选 PWM Generation CH4。

| TIM3 参数 | 当前值 |
| --- | --- |
| Prescaler、Counter Period | 23、9999 |
| Counter Mode、Clock Division | Up、DIV1 |
| Auto-reload Preload | Enable |
| PWM Mode、Pulse、Polarity、Fast Mode | PWM mode 1、0、High、Disable |

PWM 频率为 `240 MHz ÷ (23 + 1) ÷ (9999 + 1) = 1000 Hz`。一个周期有 10000 个计数，比较值 500 对应 5%。**初始 Pulse 保持 0**，板1正式镜像默认只计算建议值，两个只读专项均不启动 PWM。

<a id="rtos"></a>

### 2.5 FreeRTOS 基础配置

先检查 SYS 时基已经切换到 TIM6，再进入 `Middleware and Software Packs → FREERTOS → Mode`，将 Interface 设为 **CMSIS_V2**。在 `Config parameters` 中按下表核对。界面上被 CMSIS_V2 固定的项目保留生成值。

| 分组 | 参数 | 当前值与用途 |
| --- | --- | --- |
| Kernel settings | USE_PREEMPTION、CPU_CLOCK_HZ、TICK_RATE_HZ | Enabled、SystemCoreClock、1000 Hz |
| Kernel settings | MAX_PRIORITIES、MAX_TASK_NAME_LEN | 56、16 |
| Kernel settings | MINIMAL_STACK_SIZE | 256 Words，即 1024 字节，用于空闲任务 |
| Kernel settings | USE_16_BIT_TICKS、USE_TICKLESS_IDLE | 均关闭，后者沿用内核默认值 |
| Kernel settings | USE_MUTEXES、USE_RECURSIVE_MUTEXES、USE_COUNTING_SEMAPHORES | 均开启 |
| Kernel settings | USE_TRACE_FACILITY、QUEUE_REGISTRY_SIZE | Enabled、8 |
| Kernel settings | USE_PORT_OPTIMISED_TASK_SELECTION | Disabled |
| Memory management settings | Memory Allocation、Memory Management scheme | Dynamic / Static、heap_4 |
| Memory management settings | TOTAL_HEAP_SIZE、APPLICATION_ALLOCATED_HEAP | 16384 Bytes、Disabled，后者沿用内核默认值 |
| Hook function related definitions | USE_IDLE_HOOK、USE_TICK_HOOK | 均关闭 |
| Hook function related definitions | USE_MALLOC_FAILED_HOOK、CHECK_FOR_STACK_OVERFLOW | Enabled、Option 2，检测到堆分配失败或栈溢出时记录故障码并停机 |
| Software timer definitions | USE_TIMERS、TIMER_TASK_PRIORITY | Enabled、2 |
| Software timer definitions | TIMER_QUEUE_LENGTH、TIMER_TASK_STACK_DEPTH | 10、256 Words |
| Interrupt nesting behaviour configuration | LIBRARY_LOWEST_INTERRUPT_PRIORITY、LIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY | 15、5 |
| MPU/FPU | ENABLE_FPU、ENABLE_MPU | Enabled、Disabled。系统启动仍保留第 2.1 节的 MPU 配置 |

在 `Advanced settings → Newlib settings` 中启用 `USE_NEWLIB_REENTRANT`，为各任务保留独立的 Newlib 状态。创建任务时还要考虑这部分 RAM 开销。

在 `Include parameters` 中核对以下接口。生成文件中的宏名带 `INCLUDE_` 前缀。

| 用途 | 已启用的接口 |
| --- | --- |
| 相对延时、按周期唤醒 | `vTaskDelay`、`vTaskDelayUntil` |
| 管理任务 | `vTaskSuspend`、`vTaskDelete`、`vTaskPrioritySet`、`uxTaskPriorityGet` |
| 查询任务与调度状态 | `uxTaskGetStackHighWaterMark`、`xTaskGetSchedulerState`、`xTaskGetCurrentTaskHandle`、`eTaskGetState` |
| 查询互斥锁、延后执行回调 | `xQueueGetMutexHolder`、`xTimerPendFunctionCall` |

进入 `Tasks and Queues → Tasks`，双击已有的 `defaultTask`。本轮只配置一个应用任务。

| 编辑框 | 当前值 |
| --- | --- |
| Task Name、Entry Function | `defaultTask`、`StartDefaultTask` |
| Priority | `osPriorityNormal`，在 .ioc 中为 24 |
| Stack Size (Words) | 1024，生成代码为 `.stack_size = 1024 * 4` 字节 |
| Code Generation Option、Parameter、Allocation | Default、NULL、Dynamic |

工程设置的链接器堆、FreeRTOS 堆和任务栈是三个不同参数。当前任务从 16384 字节的 FreeRTOS 堆动态分配 4096 字节栈，任务控制块也会占用空间。板间通信、底盘、IMU、温控和诊断尚未各自创建独立任务。

<a id="nvic"></a>

### 2.6 NVIC 中断优先级

进入 `System Core → NVIC`，选择 `NVIC_PRIORITYGROUP_4`，即 4 位抢占优先级、0 位子优先级。下表列出配置值。USART1 由自有驱动设置，其余项在 .ioc 和生成代码中核对。

| 中断 | 抢占优先级 | 子优先级 | 用途 |
| --- | ---: | ---: | --- |
| FDCAN1 IT0 | 5 | 0 | CAN1，IT1 未启用 |
| FDCAN2 IT0、IT1 | 5 | 0 | CAN2 |
| FDCAN3 IT0、IT1 | 5 | 0 | CAN3 |
| DMA1 Stream1、UART5 | 5 | 0 | 遥控接收相关中断 |
| USART1 | 6 | 0 | [Uart1Buffer_Init](../Data_Transmit/Uart1_Buffer.c) 配置 NVIC，用于发送寄存器空中断。保持 .ioc 中 USART1 全局中断未勾选，避免重复生成入口 |
| TIM6_DAC | **4** | 0 | HAL 毫秒时基，只更新 HAL 计时 |
| SVC | 0 | 0 | 内核服务调用 |
| PendSV、SysTick | 15 | 0 | 任务切换、系统节拍 |

中断优先级数值越小，抢占能力越强。按当前阈值 5，外设中断 0～4 不得调用 FreeRTOS 内核接口，5～15 也只能调用允许在中断中使用的接口。任务优先级和 NVIC 优先级分开设置。

**2026-12-27 调整记录**　TIM6_DAC 抢占优先级由 15 改为 4，子优先级仍为 0。这样 TIM6 可以抢占优先级为 5 的 CAN、UART5 和 DMA 中断，继续更新 HAL 毫秒计时。SysTick 和 PendSV 仍为 15。

重新生成后，核对 [.ioc](../RM2027_Heavy.ioc) 中的 `NVIC.TIM6_DAC_IRQn` 和 [HAL 配置](../Core/Inc/stm32h7xx_hal_conf.h) 中的 `TICK_INT_PRIORITY`。本次两处分别为 4 和 `4UL`，已核对生成代码，尚未实测。TIM6 的回调只执行 `HAL_IncTick()`，不要在这里调用 FreeRTOS 接口，包括带 `FromISR` 后缀的接口。

<a id="software"></a>

### 2.7 之前的板间、四轮与温控参数

以下值在 C/H 源码中维护。修改前先确认对应板号、测试环境和单位，不需要在 .ioc 中寻找同名选项。

| 模块与来源 | 参数 | 使用范围 |
| --- | --- | --- |
| [板级调度](../Connection/Board_Config.h) | 板级服务最小间隔 1000 µs，串口摘要间隔 500000 µs | `defaultTask` 调用 `HeavyBoard_Poll()`，按 DWT 时标判断是否到期 |
| [CAN 收发](../Data_Transmit/Mc02CanBus.h) | 每路软件队列 64 槽，有效 63 帧。等待发送结果超过 3000 µs 才超时 | 与硬件 FIFO0 的 16 帧区分 |
| [CAN3 协议](../Connection/Two_Board.h) | 版本 0x02，板1 → 板2 用 0x310，反向用 0x311，周期 20 ms，在线和回显超时 100 ms，序号窗口 64 | 主机回归已验证，双板握手及断线恢复待实测 |
| [USART1 软件发送](../Data_Transmit/Uart1_Buffer.c) | 环形缓冲 4096 字节，单条格式化临时缓冲 512 字节 | 单条最多 511 字节，板级任务启用 TXE 中断，USART1 中断逐字节发送 |
| [四轮几何](../Wheel_kinematics/HeavyWheel.c) | 半径 0.075 m，轴距 0.410 m，轮距 0.550 m，减速比 3591/187 | 常态模型，车头为 x 正向，左为 y 正向，逆时针为正 |
| [四轮只读](../Test/Chassis_Readonly/Chassis_Readonly.c) | 每次轮询最多取 64 帧，样本年龄达到 100 ms 失效，四轮时差最大 10 ms，报告最小间隔 100 ms | 板1 CAN1，已见静态实板反馈 |
| [四轮速度点动](../Test/Chassis_Speed/ChassisSpeed.c) | `mc02_chassis_speed` 的板1 `SPEED5`。目标 0.850 m/s，约 2078 转子 rpm，起步 0.50 m/s²，松键减速 1.25 m/s² | 2026-12-28 按《MC02底盘相关参数汇总.md》和《MC02保护与限幅参数汇总.md》调整。改源码宏，无需修改 CubeMX。当前轮缘给定上限 0.850 m/s，内部目标限 ±3000 rpm |
| 四轮速度 PID | Kp/Ki/Kd = 2.5/4.0/0.015，积分 ±700 raw，反向衰减 10/s，微分滤波时间常数 12 ms，反馈权重 0.15，死区 2/3 rpm | 转子 rpm 与秒制步长。前馈 5–25 rpm 渐入至 300 raw，超调 10–40 rpm 撤除。目标超过 25 rpm、欠速超过 20 rpm 时附加最多 200 raw，实测达 30 rpm 撤完 |
| 行走电流与功率 | 每轮 ±7500 raw（约 9.16 A），每 4 ms 最多变化 300 raw，即 75000 raw/s。C620 手册为 16384 raw = 20 A，M3508 标称 10 A | `VIRTUAL_POWER_W` 固定 24 W，比例 1。40 W 以上按 40 W / 输入功率同步缩小速度和电流上限，达到 50 W 或无效时禁止驱动。没有真实功率保护 |
| 起步与失联 | 解锁前静止 ≤10 rpm 满 300 ms，起步前四轮时差 ≤4 ms，单轮帧龄及间隔 ≤30 ms，轮询间隔 ≤5 ms。电脑回包限时 100 ms | 本地解锁等待和单次点动各限 3 s。CAN 异常、编码器不连续、实测绝对转速 ≥2300 rpm 或单轮 ≥80 ℃ 停机。单轮 ≥55 ℃ 时该轮目标减半 |
| 反向和过流 | 目标绝对值 >60 rpm，滤波转速反向且幅值超过目标的 50% 满 400 ms 停。单轮反馈电流绝对值超过当前限幅加 500 raw（8000 raw，约 9.77 A）满 100 ms 停 | 驱动时输出绝对值达到限幅的 95% 且滤波转速绝对值 <5 rpm 连续 2 s，按 `stall` 停机。当前档限幅的 95% 为 7125 raw |
| 松键与急停 | 正常松键仅反向制动，限 750 raw。给定归零且四轮滤波轮轴角速度绝对值 <0.05 rad/s 持续 150 ms 后锁定，减速最长 1.5 s | 急停、到期、故障直接清零，停机确认 3 帧零电流。详见[专项说明与测试记录](../Test/Chassis_Speed/板1四麦轮速度闭环与电脑持续驱动说明.md) |
| [BMI088 采集](../Extern/IMU/Bmi088.c) | 加速度计 ID 0x1E，陀螺仪 ID 0x0F，单次 SPI 超时 5 ms，两次电源写入间隔至少 6 个 HAL 毫秒计数，报告及重试间隔 1500 ms | 板1正式与 IMU 只读共用，待实测 |
| [实际加热开关](../Connection/Board_Config.h) | `IMU_HEATER_ENABLE=0` 仅计算，1 允许 TIM3_CH4 输出 | 仅板1正式构建有效，默认关闭 |
| [温控限幅与保护](../Extern/IMU/ImuHeater.h) | 目标 40 ℃，最大 500 计数，达到 45 ℃ 锁定，样本年龄达到 3000 ms 关断 | [板1正式与主机共用](../Extern/IMU/板1BMI088测温与恒温控制结构、接口与实现说明.md)，未实测 |
| [温控增益](../Extern/IMU/ImuHeater.c) | Kp = 110 计数/℃，Ki = 8 计数/(℃·s) | 仿真初值，实板尚未整定 |

四轮的位置和符号沿用交接记录。下面的正负号表示整车向前滚动时，预期从电调读到的转子 rpm 符号。静止时收到四个 ID 只能确认反馈在线，实际轮位和前进方向还需核对。

| 轮位 | 电调 ID | CAN1 反馈 ID | 预期前进符号 |
| --- | ---: | --- | --- |
| RF 右前 | 1 | 0x201 | − |
| LF 左前 | 2 | 0x202 | ＋ |
| LR 左后 | 3 | 0x203 | ＋ |
| RR 右后 | 4 | 0x204 | − |

<a id="check"></a>

## 三、生成后的接口实现与核对方法

### 3.1 工程生成与构建入口

在 `Project Manager → Project` 中核对工程名 `RM2027_Heavy`、工具链 STM32CubeIDE、Heap Size `0x200`、Stack Size `0x400`。在 `Code Generator` 打开 Keep User Code when re-generating，并按外设分别生成 .c/.h。保留工程内的 HAL、启动文件和 [Flash 链接脚本](../STM32H723VGTX_FLASH.ld)。

| CubeIDE | PlatformIO 环境 | 角色宏 | 固件用途 |
| --- | --- | --- | --- |
| Debug | `mc02_board1` | `MC02_BOARD_ROLE=1` | 底盘板 |
| Release | `mc02_board2` | `MC02_BOARD_ROLE=2` | 上装板 |
| 独立专项 | `mc02_chassis_readonly` | 继承板1 | 四轮反馈 |
| 独立专项 | `mc02_imu_readonly` | 继承板1 | BMI088 身份和温度 |

两板共用 `MC02_DUAL_BOARD=1`。PlatformIO 选本机 `platformio/ststm32`，板卡为 [dm_mc02_h723vgt6](../boards/dm_mc02_h723vgt6.json)，上传和调试为 CMSIS-DAP，串口监视为 115200。本轮 RTOS 构建使用 ST STM32 20.1.0、ARM GCC 7.2.1，新构建以日志为准。

### 3.2 外设初始化与时基

1. `main()` 先执行 `MPU_Config()`、`HAL_Init()`、`SystemClock_Config()`。之后按 GPIO → DMA → FDCAN1/2/3 → USART1 → UART5 → SPI2 → TIM3 的顺序初始化。
2. `HAL_InitTick(TickPriority)` 用 APB1 计时器时钟生成 1 ms 中断。`TIM6_DAC_IRQHandler()` 调用 HAL 的处理函数，`HAL_TIM_PeriodElapsedCallback()` 仅在 TIM6 分支执行 `HAL_IncTick()`。
3. `SysTick_Handler()` 由 [CMSIS_RTOS_V2](../Middlewares/Third_Party/FreeRTOS/Source/CMSIS_RTOS_V2/cmsis_os2.c) 提供。重新生成后检查是否有重复的 SysTick、PendSV 或 SVC 入口。
4. `HeavyBoard_Init(&hfdcan1, &hfdcan2, &hfdcan3)` 在外设初始化后调用一次。正式固件绑定三路句柄，两个只读专项各自替换板级实现。初始化失败进入 `Error_Handler()`。

<a id="runtime"></a>

### 3.3 调度器与保护接口

1. [main.c](../Core/Src/main.c) 在 `USER CODE 2` 完成板级初始化，随后调用 `osKernelInitialize()`。在 [freertos.c](../Core/Src/freertos.c) 中，`MX_FREERTOS_Init()` 先确认内核就绪，再用 `osThreadNew(StartDefaultTask, NULL, &defaultTask_attributes)` 创建唯一应用任务并检查句柄。`osKernelStart()` 若返回，`USER CODE 3` 直接进入 `Error_Handler()`。
2. `StartDefaultTask(void *argument)` 不使用传入的空指针。每轮执行一次 `HeavyBoard_Poll()`，更新统计，再调用 `osDelay(1U)` 等下一个节拍。调用时距下个节拍可能不足 1 ms，唤醒后也可能延迟运行。正式固件再用 DWT 检查 1000 µs 最小间隔，迟到时只处理一次。CAN3 心跳和串口报告各自按时间判断。
3. `Uart1Buffer_Poll()` 只在队列非空时启用发送中断。任务等待节拍时，`USART1_IRQHandler()` 仍可逐字节发送。2026-12-27 将 BMI088 电源写入之间的 `osDelay(6U)` 改为跨轮询检查 HAL 毫秒差，预留一拍满足 5 ms 等待，期间继续服务 CAN3 和遥控。
4. `vApplicationStackOverflowHook(xTask, pcTaskName)` 收到出错任务句柄与名称后只记录故障码。`vApplicationMallocFailedHook()` 在 FreeRTOS 分配失败时记录故障码。两者都进入 `Error_Handler()` 关闭中断并停机，故障路径不再分配内存或打印串口。

在 CubeIDE 的 Expressions 中观察以下文件内变量。若程序停机，先看调用栈和 `rtosFault`。外设初始化失败或调度器意外返回会直接停机，故障码可能仍为 0。

| 变量 | 含义与核对方法 |
| --- | --- |
| `boardPollCount` | 已完成的板级轮询次数。间隔一段时间读取应增长，允许 32 位回绕。它不等于 CAN3 发帧数 |
| `boardStackFreeWords` | 当前任务自启动以来最少剩余的栈字数，乘 4 得字节。用包含最长串口报告的工作负载检查 |
| `heapFreeMinBytes` | FreeRTOS 堆自启动以来最少剩余的字节数。与链接器堆分开检查 |
| `rtosFault` | 0 未记录异常，1 内核未就绪，2 任务创建失败，3 栈溢出，4 堆分配失败，5 板级任务延时失败 |

两项余量从任务启动后约 1 秒开始更新，每隔至少 1000 tick 读取一次。首次采样前的零值不能判断内存是否耗尽。主机回归中的 512 字和 6000 字节均为模拟值。

### 3.4 复查顺序

CubeIDE 与 PlatformIO 共用 `Middlewares/Third_Party/FreeRTOS/Source` 的内核、`CMSIS_RTOS_V2/cmsis_os2.c`、`portable/GCC/ARM_CM4F/port.c` 和 `portable/MemMang/heap_4.c`。目标仍为 Cortex-M7。重新生成后确认只有一份移植层和一份堆实现。在工程根目录执行以下命令，第一条仅测任务，第二条包含全部主机回归和四个 PlatformIO 环境。

```bash
bash HOST_BACK_TEST/RTOS/Python/run_host_tests.sh
bash scripts/Python/check.sh
bash scripts/Python/build_cubeide.sh
```

2026-12-27 已通过[任务主机回归](../HOST_BACK_TEST/RTOS/FreeRTOS板级任务与异常处理主机回归说明.md)及双工具链构建。已核对六份 ELF 的 SVC、PendSV、SysTick、TIM6_DAC 和 USART1 中断向量。上板后先检查 `uwTick` 和 `boardPollCount` 是否持续更新，再看栈、堆和串口。正式镜像观察 `B1LINK` 或 `B2LINK`，双板连接后核对 CAN3 收发、回显与断线恢复。
