/**
  * @file    test_board_runtime.c
  * @brief   双角色启动、调度和 CAN3 发送完成行为主机回归。
  */
#include "HeavyBoard.h"
#include "Board_Config.h"
#include "Mc02CanBus.h"
#include "Uart1_Buffer.h"
#include "Board_Diagnostics.h"
#include "Two_Board_Service.h"
#include <assert.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

static uint32_t nowUs;
static unsigned busInitCount, uartInitCount, uartPollCount, reports, abortCount, submits;
static bool failSend;
static bool completeTx;
static Mc02CanTxRequest *activeRequest;
static const Link *lastReport;

/**
 * @brief 主机桩检查三个句柄并统计初始化次数。
 */
HAL_StatusTypeDef Mc02Can_Init(FDCAN_HandleTypeDef *a, FDCAN_HandleTypeDef *b,
                              FDCAN_HandleTypeDef *c)
{
  assert(a && b && c);
  busInitCount++;
  return HAL_OK;
}
/**
 * @brief 返回测试程序推进的模拟时钟，单位 µs。
 */
uint64_t Mc02Can_TimeUs64(void) { return nowUs; }
/**
 * @brief 测试桩的总线轮询入口，发送完成由 TxPoll 单独注入。
 */
void Mc02Can_Poll(void) { }
/**
 * @brief 仅在测试置位完成标志后，为模拟在途对象写回成功结果。
 */
void Mc02Can_TxPoll(void)
{
  if (activeRequest && completeTx)
  {
    activeRequest->Flags = FDCAN_TX_EVENT;
    activeRequest->Pending = 0;
    activeRequest = NULL;
    completeTx = false;
  }
}
/**
 * @brief 验证应用读取 CAN3，并以空软件队列模拟尚无对端帧的工况。
 */
bool Mc02Can_TakeRxBus(uint8_t bus, Mc02CanFrame *frame)
{
  assert(bus == 3U && frame);
  return false;
}
/**
 * @brief 核对上电链路帧的角色和方向，并按测试开关模拟受理或忙。
 */
HAL_StatusTypeDef Mc02Can_SendRequest(uint8_t bus, uint16_t id, uint8_t dlc,
                                     const uint8_t *data, Mc02CanTxRequest *request)
{
  assert(bus == 3U && dlc == 8U);
  assert(id == (MC02_BOARD_ROLE == 1 ? 0x310U : 0x311U));
  assert(data[0] == LINK_VERSION);
#if MC02_BOARD_ROLE == 1
  assert(data[3] == REQ_STATUS); /* 上电只查询，不申请运动。 */
#else
  assert((data[3] & (ST_FRICTION_VALID | ST_UPPER_VALID | ST_DIAL_READY)) == 0);
#endif
  submits++;
  if (failSend) return HAL_BUSY;
  assert(!activeRequest);
  request->Pending = 1;
  request->Flags = 0;
  activeRequest = request;
  return HAL_OK;
}
/**
 * @brief 核对中止针对同一请求对象，结束模拟事务并记录次数。
 */
void Mc02Can_Abort(Mc02CanTxRequest *request)
{
  assert(request == activeRequest);
  request->Pending = 0;
  request->Flags = 0;
  activeRequest = NULL;
  abortCount++;
}
/**
 * @brief 记录板级代码初始化串口队列的次数，供断言检查。
 */
void Uart1Buffer_Init(void) { uartInitCount++; }
/**
 * @brief 记录板级主循环访问模拟串口的次数。
 */
void Uart1Buffer_Poll(void) { uartPollCount++; }
/**
 * @brief 主机桩接收格式串，不访问 USART 寄存器。
 */
void Uart1Buffer_Printf(const char *format, ...) { (void)format; }
/**
 * @brief 断言启动报告中的角色与本次测试构建一致。
 */
void BoardDiagnostics_ReportStartup(uint8_t role) { assert(role == MC02_BOARD_ROLE); }
/**
 * @brief 保存最近报告的实例指针与次数，供主程序核对节拍和发送计数。
 */
void BoardDiagnostics_ReportLink(const Link *link)
{
  lastReport = link;
  reports++;
}
/**
 * @brief 用模拟时钟驱动本板主循环，检查发送完成、失败、超时与报告节拍。
 */
int main(void)
{
  FDCAN_HandleTypeDef a = {1}, b = {2}, c = {3};
  uint32_t counters[5];
  HeavyBoard_Poll();
  assert(uartPollCount == 0);
  assert(HeavyBoard_Init(&a, &b, &c) == HAL_OK);
  assert(busInitCount == 1 && uartInitCount == 1 && submits == 0);
  assert(HeavyBoard_Init(&a, &b, &c) == HAL_ERROR);
  assert(busInitCount == 1);
  nowUs = 1000;
  HeavyBoard_Poll();
  assert(submits == 0);
  nowUs = 20000;
  HeavyBoard_Poll();
  assert(submits == 1 && activeRequest);
  TwoBoardService_ReadCounters(counters);
  assert(counters[0] == 1 && counters[2] == 0);
  completeTx = true;
  nowUs = 21000;
  HeavyBoard_Poll();
  TwoBoardService_ReadCounters(counters);
  assert(counters[2] == 1 && !activeRequest);
  failSend = true;
  nowUs = 40000;
  HeavyBoard_Poll();
  TwoBoardService_ReadCounters(counters);
  assert(counters[1] == 1 && !activeRequest);
  failSend = false;
  nowUs = 60000;
  HeavyBoard_Poll();
  assert(activeRequest);
  nowUs = 81000;
  HeavyBoard_Poll();
  assert(abortCount == 1);
  TwoBoardService_ReadCounters(counters);
  assert(counters[3] == 1);
  nowUs = 500000;
  HeavyBoard_Poll();
  assert(reports == 1 && lastReport);
  assert(lastReport->tx_frames == 1); /* 失败与超时均不提交协议发送历史。 */
  unsigned oldReports = reports;
  HeavyBoard_Poll();
  assert(reports == oldReports);
  printf("ok board runtime role%d\n", MC02_BOARD_ROLE);
  return 0;
}
