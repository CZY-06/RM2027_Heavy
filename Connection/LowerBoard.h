/**
  * @file    LowerBoard.h
  * @brief   重装板1底盘角色的初始化、轮询与报告接口。
  */
#ifndef LOWER_BOARD_H
#define LOWER_BOARD_H                    /*!< 防止重复包含。 */

/**
 * @brief 由 HeavyBoard_Init 选中板1底盘角色后调用，建立本端独立协议状态并排入启动提示。
 */
void LowerBoard_Init(void);

/**
 * @brief 在主循环的链路服务节拍中传入板1底盘的状态与当前微秒时标，推进 CAN3 收发。
 */
void LowerBoard_Poll(void);

/**
 * @brief 从板1底盘的协议实例读取诊断字段，将摘要排入 USART1 软件队列。
 */
void LowerBoard_Report(void);

#endif /* LOWER_BOARD_H */
