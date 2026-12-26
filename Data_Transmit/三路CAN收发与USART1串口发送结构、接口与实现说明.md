# 三路 CAN 收发与 USART1 串口发送结构、接口与实现说明

## 一、目录结构与调用逻辑

`Data_Transmit/` 负责两条数据路径。CAN 接收时，中断从硬件 FIFO0 取帧，按总线分别入队，主循环再取走。CAN 发送时，主循环把一帧交给 CAN 控制器，并保留这帧的请求对象。后续轮询读取本机控制器的发送事件（TX Event），把发送结果写回该对象。USART1 负责发送诊断文本，先将文本放入软件环形缓冲，再由主循环送入串口发送寄存器。

| 模块 | 管理的状态 | 声明与实现 |
| --- | --- | --- |
| `Mc02CanBus` | FDCAN1/2/3 句柄、各自的接收队列和在途请求、共用微秒时基、逐总线统计 | [Mc02CanBus.h](Mc02CanBus.h) · [Mc02CanBus.c](Mc02CanBus.c) |
| `Uart1_Buffer` | USART1 发送缓冲及读写位置。文本由诊断层提供，串口参数由 CubeMX 初始化 | [Uart1_Buffer.h](Uart1_Buffer.h) · [Uart1_Buffer.c](Uart1_Buffer.c) |

**上电。** `main` 完成外设初始化后，`HeavyBoard_Init` 先将三个 FDCAN 句柄交给 `Mc02Can_Init`。成功后调用 `Uart1Buffer_Init` 清空发送队列，再初始化本板的双板通信服务。USART1 调试口使用 PA9 TX、PA10 RX、115200 8N1。见 [板级入口](../Connection/HeavyBoard.c) 和 [串口初始化](../Core/Src/usart.c)。

**运行。** CAN1、CAN2、CAN3 分别收包。双板服务在主循环中轮询发送完成状态，并用 `Mc02Can_TakeRxBus` 按到达顺序取出 CAN3 队列中的帧，交给协议层处理。诊断层用 `Uart1Buffer_Printf` 写入文本，每轮 `HeavyBoard_Poll` 最后调用 `Uart1Buffer_Poll`。设备帧的放行规则由 `Mc02Can_CheckRx`、`Mc02Can_CheckTx` 提供，CAN3 的序号和回显由双板协议管理。见 [CAN3 服务](../Connection/Two_Board_Service.c)、[串口诊断](../Connection/Board_Diagnostics.c) 和 [帧校验接口](../Extern/Common/Mc02CanProtocol.h)。

```mermaid
flowchart TD
    IRQ[FDCAN 接收中断] --> Check[读 FIFO0、记时标、校验]
    Check --> Q[对应总线的软件队列]
    Q --> App[主循环按总线取帧]
    App --> Req[提交 CAN 发送请求]
    Req --> FIFO[硬件 TX FIFO]
    FIFO --> Ev[TX Event]
    Ev --> Done[主循环按标记更新请求结果]
    Diag[诊断文本] --> UQ[USART1 软件环形缓冲]
    UQ --> UART[主循环在 TDR 可写时逐字节发送]
```

**读到 `_Poll()` 时，看它每次检查什么。** 例如，`Uart1Buffer_Printf()` 先把一行 `B1LINK` 日志排进软件队列。随后主循环每次调用 `Uart1Buffer_Poll()`，只要 USART1 能接收下一个字节，就继续写；寄存器忙或队列空，就返回。下次调用从上次停下的位置继续。`Mc02Can_TxPoll()` 则检查三路 CAN 有没有发送完成事件，或者有没有等到超时的请求。调用一次 `Poll()` 不代表一定发出了一帧或一个字节。

例如，`Mc02Can_SendRequest` 返回 `HAL_OK` 时，帧已经进入硬件发送 FIFO，`request->Pending` 为 1。后续轮询处理结果时，先看 `Pending` 是否清零，再看 `Flags` 是否含 `FDCAN_TX_EVENT`。板1如何用回显确认板2收到了查询，见 [一帧查询的收发流程](../Connection/双MC02板间通信结构、接口与实现说明.md#跟着一帧查询读懂收发流程)。

## 二、函数接口、作用与参数

总线号 `bus` 取 1、2、3，对应 FDCAN1、2、3。统计数组按 `bus - 1` 索引。`Mc02CanFrame` 保存来源 `bus`、标准帧 `id`、有效字节数 `dlc`、载荷 `data[8]` 及 `rx_us`。`rx_us` 是软件从硬件 FIFO 读出该帧后取得的微秒时标。

### CAN 初始化、时间和统计

| 接口 | 参数与作用 | 返回值 |
| --- | --- | --- |
| `Mc02Can_Init(can1, can2, can3)` | 三个非空 `FDCAN_HandleTypeDef *` 按物理端口顺序传入。调用前完成对应 `MX_FDCANx_Init` | `HAL_OK` 表示初始化和布局检查通过，空句柄、HAL 操作失败或布局检查失败返回 `HAL_ERROR` |
| `Mc02Can_MessageRamLayoutOk()` | 无参。检查当前绑定的三个句柄在共享 Message RAM 内使用的区间 | `true` 表示三段均有效且互不重叠 |
| `Mc02Can_TimeUs64()` | 无参。从已启用的 DWT 周期计数器更新软件时基 | `uint64_t`，自本次 CAN 服务初始化以来累计的微秒数 |
| `Mc02Can_Micros()` | 无参。读取相同时基，供 32 位时间差计算使用 | `uint32_t`，累计微秒数的低 32 位 |
| `Mc02Can_ResetStats()` | 无参。清零三路总线共用的 `g_mc02_can_stats` 统计结构 | `void` |

### CAN 接收和发送

| 接口 | 参数与作用 | 返回值 |
| --- | --- | --- |
| `Mc02Can_Poll()` | 无参。主循环更新时基，处理三路发送事件与错误状态 | `void` |
| `Mc02Can_TakeRxBus(bus, out)` | `out` 是调用者提供的可写 `Mc02CanFrame *`。从 `bus` 队首弹出一帧并复制到 `*out` | `true` 表示取到帧，队列空、总线号无效或 `out` 为空时为 `false` |
| `Mc02Can_TakeRx(out)` | `out` 同上。按 CAN1、CAN2、CAN3 的顺序查找可取帧，来源见 `out->bus` | `true` 表示已复制并弹出一帧，否则为 `false` |
| `Mc02Can_SendRequest(bus, id, dlc, data, request)` | `id` 为标准帧标识符，`dlc` 为 0–8 之间的载荷字节数，具体长度受帧规则约束。`data` 为非空的 8 字节载荷缓冲。`request` 为可写 `Mc02CanTxRequest *`，须保留到 `Pending` 清零 | `HAL_OK` 为驱动受理，`HAL_BUSY` 为该路已有在途请求，`HAL_ERROR` 为参数、初始化状态、帧校验或硬件入队失败 |
| `Mc02Can_Send(bus, id, dlc, data)` | 四个参数同上。内部为每路总线保存请求对象，调用者只获取提交结果 | `bool`，仅当 `Mc02Can_SendRequest` 返回 `HAL_OK` 时为 `true` |
| `Mc02Can_TxPoll()` | 无参。推进各总线 TX Event、发送超时和错误状态 | `void`；结果写入关联请求和统计结构 |
| `Mc02Can_Abort(request)` | `request` 是提交时使用的同一个对象。请求硬件中止与它关联的在途发送 | `void`；调用后继续轮询 `Pending` 和 `Flags` |

每路总线可同时跟踪一笔发送。请求受理后 `Bus` 记录总线号，`SubmitUs` 记录提交时刻。发送结束时 `DoneUs` 记录处理结果的时刻，两者单位均为 µs。请求在途期间，调用者需保留该对象，供服务层回写。

### HAL 中断回调

| 回调 | 参数与作用 | 返回值 |
| --- | --- | --- |
| `HAL_FDCAN_RxFifo0Callback(hfdcan, RxFifo0ITs)` | `hfdcan` 标识发生中断的外设。`RxFifo0ITs` 是 FIFO0 中断位掩码，用于判断丢帧事件。由 HAL 调用 | `void` |
| `HAL_FDCAN_ErrorStatusCallback(hfdcan, ErrorStatusITs)` | `hfdcan` 标识外设。`ErrorStatusITs` 是错误中断位掩码，可同时包含 Bus Off、Error Passive、Error Warning | `void` |

### USART1 文本发送

| 接口 | 参数与作用 | 返回值 |
| --- | --- | --- |
| `Uart1Buffer_Init()` | 无参。USART1 硬件初始化后调用，清空软件发送队列 | `void` |
| `Uart1Buffer_Printf(format, ...)` | `format` 是有效的 `printf` 格式串，后续参数按格式传入。主循环格式化一条文本并尝试入队 | `void`；接口不回报本条文本是否成功排队 |
| `Uart1Buffer_Poll()` | 无参。主循环尽可能发送当前队列中的字节 | `void` |

## 三、各接口的实现

### 初始化、共享内存与时间

**`Mc02Can_Init`** 检查三个句柄，清空统计、接收队列、在途请求指针及标记序号，按传入顺序保存句柄。随后启用 DWT `CYCCNT` 并清零软件时基。对每路 FDCAN，依次设置全局过滤、启动外设并启用 FIFO0 与错误通知。全局过滤将未匹配的标准帧送入 FIFO0，拒绝未匹配的扩展帧和远程帧。最后调用布局检查，成功后才置 `inited`。若中途有 HAL 操作失败，函数立即返回，之前已启动的端口没有回滚步骤。见 [Mc02CanBus.c](Mc02CanBus.c)。

**`Mc02Can_MessageRamLayoutOk`** 从 HAL 已算出的 `StandardFilterSA` 和 `EndAddress` 取得每路区间。减去 `SRAMCAN_BASE` 再除以 4，将地址换成 32 位字偏移。对每段 `[start, end)` 检查 `start < end`、`end ≤ 2560`，再与之前的区间逐一比较。相邻段可共享边界，交叠则返回 `false`。

**`Mc02Can_TimeUs64`** 保存中断屏蔽状态，在临界区内读取 `CYCCNT`，用 32 位无符号差求距上次采样经过的周期数。按 480 周期/µs 累加整微秒，余数留给下一次采样，最后恢复原中断状态。该换算依赖当前 480 MHz 内核时钟。硬件计数约 8.95 s 绕回一次，因此两次更新之间需小于一个完整绕回周期。

**`Mc02Can_Micros`** 调用 `Mc02Can_TimeUs64` 并截取低 32 位。其返回值约每 71.6 分钟绕回一次；上层以无符号差值计算较短的经过时间。

**`Mc02Can_ResetStats`** 保存 `PRIMASK`，临时关中断并将整个统计结构清零，再恢复原中断状态。操作范围只涉及统计数据。若清零时有在途事务，判断该请求是否结束应读取请求对象的 `Pending`。

### 接收队列与错误回调

**`HAL_FDCAN_RxFifo0Callback`** 通过句柄地址匹配总线，未知句柄直接返回。发现 FIFO0 Message Lost 时增加该路硬件丢帧计数并清除标志。随后从硬件 FIFO0 最多读取 16 帧，每帧先取时标，再检查经典标准数据帧格式、DLC 和角色路由。合法帧进入对应的软件环形队列。队列有 64 个槽，保留一个槽区分空和满，最多存 63 帧。队列满时丢弃新帧并增加 `rx_queue_drops`。格式或路由拒收时，保存最近被拒帧的原因、ID、数据和时刻。

**`Mc02Can_TakeRxBus`** 检查 `out` 和总线号后进入临界区。队列非空时，先复制队尾所指的整帧，再移动读指针，恢复中断状态并返回 `true`。返回 `false` 时不写输出对象。

**`Mc02Can_TakeRx`** 按总线号从小到大调用 `Mc02Can_TakeRxBus`，成功一次即返回。它保持各总线内部的 FIFO 顺序；跨总线的返回顺序由扫描优先级决定。

**`HAL_FDCAN_ErrorStatusCallback`** 匹配句柄后，分别按中断位累加 `bus_offs`、`error_passive`、`error_warnings`。随后读取协议状态寄存器，刷新对应的当前状态位。因此，判断“发生过几次”与“现在是否仍处于该状态”要读取不同字段。

### 发送事务与轮询

**`Mc02Can_SendRequest`** 检查初始化状态、端口和指针，先轮询已有发送，再检查 DLC 和协议路由。总线仍有在途请求时返回 `HAL_BUSY`。通过检查后，函数构造经典标准帧，要求硬件保存 TX Event，并为这次发送分配一个 8 位 `MessageMarker`。硬件入队成功后才登记调用者的 `request`，置 `Pending = 1`、`Flags = 0`、`DoneUs = 0` 并写入提交时刻。

**`Mc02Can_Send`** 先检查总线号，再按 `bus - 1` 选取内部静态请求，调用 `Mc02Can_SendRequest`。它把提交结果折算为布尔值，适合只需要知道本次是否入队的调用者。

**`Mc02Can_TxPoll`** 初始化后轮询三路总线。对每路依次取出 TX Event，将事件标记与当前请求匹配。事件表明已发送（包括中止请求发出后仍成功发送）时，写入 `Flags = FDCAN_TX_EVENT`，清零 `Pending`，记录 `DoneUs` 并释放该路在途槽位。若仍在途且距 `SubmitUs` 已超过 3000 µs，软件请求硬件中止，清零 `Flags` 与 `Pending`，同时记录失败和超时。每路最后更新错误状态。

**`Mc02Can_Abort`** 空指针或已经结束的请求会立即返回。对于仍在途的请求，按对象地址查找所属总线，匹配后向 HAL 发出中止请求。此函数不会直接写 `Pending` 或 `DoneUs`，后续发送事件或软件超时才结束跟踪。

**`Mc02Can_Poll`** 初始化后先调用 `Mc02Can_TimeUs64` 更新持续时基，再逐路处理 TX Event、超时及错误状态。接收帧入队由中断驱动，取出帧则由上层调用 `TakeRxBus` 或 `TakeRx`。

### USART1 环形发送

**`Uart1Buffer_Init`** 将写指针 `txHead` 和读指针 `txTail` 同时置零。若队列中还存有文本，此操作会清空待发内容。串口引脚、波特率和使能由 `MX_USART1_UART_Init` 负责。见 [Uart1_Buffer.c](Uart1_Buffer.c)。

**`Uart1Buffer_Printf`** 用 `vsnprintf` 将可变参数格式化到 512 字节的局部缓冲。长度小于等于零时返回，超长时截取最多 511 字节。内部 `PushText` 计算环形队列的剩余空间，能够容纳才写入本次整段文本。队列物理容量为 4096 字节，可用容量为 4095 字节；空间不足时原队列保留，本次文本整段丢弃。格式化和入队由单一主循环调用。

**`Uart1Buffer_Poll`** 在队列非空且 `TXE_TXFNF` 置位时写入一个字节到 `USART1->TDR`，随后移动读指针。寄存器暂时不可写时立即退出，下轮从当前读指针继续。因此，格式化文本成功、写入发送队列和字节离开串口分别对应不同的时刻。
