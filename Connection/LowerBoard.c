/**
  * @file    LowerBoard.c
  * @brief   板1角色链路调度，当前保持电机运动输出关闭。
  */
#include "LowerBoard.h"
#include "Board_Config.h"

#if RM2027_BOARD_ROLE == RM2027_ROLE_LOWER
#include "Mc02CanBus.h"
#include "Two_Board_Service.h"
#include "Board_Diagnostics.h"

static Link lowerLink;


/** @brief 初始化本板链路，上电不申请动作许可。 */
void LowerBoard_Init(void)
{
  link_init(&lowerLink, BOARD1, (uint32_t)Mc02Can_TimeUs64());

  link_set_board1_request(&lowerLink, REQ_STATUS);

  BoardDiagnostics_ReportStartup(BOARD1);
}


/** @brief 推进 CAN3 发送事务、接收和超时处理。 */
void LowerBoard_Poll(void)
{
  (void)TwoBoardService_Poll(&lowerLink, (uint32_t)Mc02Can_TimeUs64());
}


/** @brief 输出本板链路摘要。 */
void LowerBoard_Report(void)
{
  BoardDiagnostics_ReportLink(&lowerLink);
}
#endif /* RM2027_BOARD_ROLE */
