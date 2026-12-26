# RM2027_Heavy

RoboMaster 2027 重装机器人双 DM-MC02 工程。板1负责底盘，板2负责 Pitch 与上装，三路经典 CAN 使用 1 Mbit/s，两板 CAN3 直连。当前运行内容为 CAN3 链路和 USART1 诊断，电机运动输出关闭。

**快速入口**　[当前工程进度](当前工程进度情况.md) · [工程结构与数据流](V1整车工程结构、数据流与维护指南.md) · [双板通信模块](Connection/双MC02板间通信结构、接口与实现说明.md) · [CubeIDE 维护](STM32CubeIDE自动生成目录与维护说明.md) · [构建与烧录](Flashing_Methods/双MC02构建与烧录说明.md)

## 工程结构

整体沿用步兵工程的中文模块文档和公共执行层风格。按本项目最新要求，双板相关代码统一放在 `Connection/`，源码和构建入口集中在同一项目目录中。

```text
RM2027_Heavy/
├── Core/                         CubeIDE 生成的外设、启动和 main
├── Drivers/                      STM32H7 HAL 与 CMSIS
├── Data_Transmit/                三路 FDCAN 收发与 USART1 环形发送
├── Wheel_kinematics/             重装四麦轮正逆解与转子 rpm 换算
├── Extern/Common/                设备帧路由与编解码
├── Connection/                  双板入口、协议、CAN3 服务、配置与诊断
├── Flashing_Methods/             构建产物、板角色与烧录边界说明
├── Connection_area/             原始交接材料
├── Test/Dual_Board/              协议、路由和板级主机回归
├── trash_can/                    已确认完成的专项测试归档，当前为空
├── boards/                       PlatformIO MC02 板卡定义
├── scripts/                      构建与检查脚本
├── RM2027_Heavy.ioc              三路 FDCAN、双串口与 DMA 配置
└── platformio.ini               板1、板2同源构建环境
```

仅建立已有实现需要的模块。电机驱动、底盘、龙门架、腿部和发射控制将在对应阶段接入。

## 模块导航

| 修改内容 | 源码和说明 |
| --- | --- |
| 初始化与板角色 | [HeavyBoard.c](Connection/HeavyBoard.c)、[Board_Config.h](Connection/Board_Config.h)、[接口说明](Connection/双MC02板间通信结构、接口与实现说明.md#统一初始化与调度) |
| CAN 接收与发送 | [Mc02CanBus.c](Data_Transmit/Mc02CanBus.c)、[通信接口](Data_Transmit/三路CAN收发与USART1串口发送结构、接口与实现说明.md) |
| 四麦轮解算 | [重装四麦轮运动解算说明](Wheel_kinematics/重装四麦轮运动解算结构、接口与实现说明.md) |
| 电机帧路由与编解码 | [Mc02CanProtocol.c](Extern/Common/Mc02CanProtocol.c) |
| CAN3 会话与许可 | [Two_Board.c](Connection/Two_Board.c)、[协议说明](Connection/双MC02板间通信结构、接口与实现说明.md#接收超时与状态读取) |
| CAN3 主循环服务 | [Two_Board_Service.c](Connection/Two_Board_Service.c) |
| 串口诊断字段 | [Board_Diagnostics.c](Connection/Board_Diagnostics.c)、[字段说明](Connection/双MC02板间通信结构、接口与实现说明.md#串口诊断实现) |
| 板1四麦轮台架联检 | [只读反馈、串口字段与轮向验收](Test/Chassis_Readonly/板1四麦轮只读联检结构、接口与实现说明.md)，环境 `mc02_chassis_readonly` |
| 回归测试 | [专项测试指南](Test/模块测试编译与接手说明.md) |

## 板卡与总线

| 板卡 | CAN1 | CAN2 | CAN3 |
| --- | --- | --- | --- |
| 板1，底盘 | 四麦轮 M3508，ID1–4 | 达妙履带与后腿，ID1–4，拨盘 ID5 预留 | 接板2 CAN3 |
| 板2，上装 | 双摩擦轮，左 ID1、右 ID2 | 三龙门架、Pitch、自锁 | 接板1 CAN3 |

板2设备口仍须实接核对，Pitch 型号和协议模式尚未实测确认。配置与历史试验背景见 [原始交接](Connection_area/重装交接1225.md)。

## 构建

在本目录执行，命令均不烧录。

```bash
bash Test/Dual_Board/run_host_tests.sh
pio run -e mc02_board1 -e mc02_board2
bash scripts/build_cubeide.sh
```

| 构建工具 | 板1底盘 | 板2上装 |
| --- | --- | --- |
| PlatformIO | `mc02_board1` | `mc02_board2` |
| CubeIDE 1.19.0 | `Debug` | `Release` |

沿用现有板角色映射。选择 CubeIDE 配置时同时确认板角色，Debug 与 Release 在本项目中分别对应不同板卡。

日常构建由 PlatformIO 解析 `platformio/ststm32`。本机默认选用 ST STM32 20.1.0 和 ARM GCC 7.2.1。运行下面的命令会先执行主机回归，再构建板1与板2。

```bash
bash scripts/check.sh
```

## 当前边界

- 三路外设由 CubeMX 初始化，应用只在 `main.c` 的 `USER CODE` 区绑定和轮询。
- UART5 SBUS 已初始化为 PD2 接收、100000、9B/Even/2，但尚未启动 DMA 接收或接入遥控解码。
- CAN1、CAN2 帧过滤与入队保留，逐轴只读采集和显示尚未完成。
- 两板仅发送 CAN3 心跳。板2准备位保持零，板1不发动作许可申请。
- 单 DAP 升级尚未实现。未烧录、未做双板或整车实测。
