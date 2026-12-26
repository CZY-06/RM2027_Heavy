# STM32CubeIDE 自动生成目录与维护说明

## 工程入口

CubeIDE 项目名为 `RM2027_Heavy`，打开本目录的 `.project`，外设配置保存在 `RM2027_Heavy.ioc`。已删除的 `RM2027_MC02` 不再作为源码或构建依赖。

## 文件职责

| 文件或目录 | 维护方式 |
| --- | --- |
| `RM2027_Heavy.ioc` | CubeMX 外设、引脚、时钟、DMA 和 NVIC 配置 |
| `Core/Src/main.c` | 保留生成结构，仅在 USER CODE 区调用应用 |
| `Core/Src/fdcan.c`、`usart.c`、`dma.c` | 采用已确认的 CubeMX 生成配置 |
| `Connection/Board_Config.h` | 自有板角色和服务周期配置 |
| `Connection/`、`Data_Transmit/`、`Extern/` | 自有模块，分别列入两种工具的构建入口 |
| `Drivers/`、链接脚本、启动文件 | 保留 H723 配套版本，不从 C 板复制覆盖 |

## 再生成维护

`main.c` 的 `USER CODE Includes` 包含 `HeavyBoard.h`，`USER CODE 2` 调用 `HeavyBoard_Init()`，`USER CODE 3` 调用 `HeavyBoard_Poll()`。当前只存在一个 main，已移除原两份角色 main 中重复的时钟、MPU 与外设初始化。

本次目录归并未修改 `.ioc`。它当前启用了 Keep User Code，重新生成时应检查三个 USER CODE 入口、自有源目录和角色宏仍在。新增源目录时同步检查 `.cproject` 与 `platformio.ini`。

两套 CubeIDE 配置均包含 `Connection`、`Data_Transmit`、`Extern` 的源目录及头文件路径，构建路径使用项目变量。Eclipse `.cproject` 的 fileVersion 处理指令需要保留。

## 板角色

| CubeIDE 配置 | PlatformIO 环境 | 宏 |
| --- | --- | --- |
| Debug | mc02_board1 | `MC02_DUAL_BOARD=1`、`MC02_BOARD_ROLE=1` |
| Release | mc02_board2 | `MC02_DUAL_BOARD=1`、`MC02_BOARD_ROLE=2` |

本轮沿用既有映射，两个配置对应不同物理板。`Board_Config.h` 会拒绝缺失或非法的角色值。

## 验证

```bash
bash scripts/build_cubeide.sh
bash scripts/check.sh --platform ststm32@20.1.0
```

CubeIDE 脚本使用独立临时工作区，并实际构建 Debug 与 Release。PlatformIO 替代平台参数只对该次检查有效，工程仍锁定 20.0.0。

UART5 接收 DMA 缓冲区的位置和缓存一致性将在接入遥控接收时处理。当前只初始化 UART5 和 DMA 外设，不启动接收。
