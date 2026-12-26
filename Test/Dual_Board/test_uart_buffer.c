/**
  * @file    test_uart_buffer.c
  * @brief   UART1 环形队列不阻塞、整条丢弃与回绕行为主机回归。
  */
#include "Uart1_Buffer.h"
#include "usart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

HostUsart hostUsart1;

/**
 * @brief 用模拟 USART1 寄存器验证不可写时返回、满队列处理和环形回绕。
 */
int main(void)
{
  Uart1Buffer_Init();
  hostUsart1.TDR = 0xAA;
  hostUsart1.ISR = 0;
  Uart1Buffer_Printf("hello");
  Uart1Buffer_Poll();
  assert(hostUsart1.TDR == 0xAA);
  hostUsart1.ISR = USART_ISR_TXE_TXFNF;
  Uart1Buffer_Poll();
  assert(hostUsart1.TDR == 'o');
  hostUsart1.TDR = 0xAA;
  Uart1Buffer_Poll();
  assert(hostUsart1.TDR == 0xAA);

  char block[512];
  memset(block, 'A', 511);
  block[511] = '\0';
  for (unsigned i = 0; i < 8; ++i) Uart1Buffer_Printf("%s", block);
  Uart1Buffer_Printf("TOOLONG"); /* 剩余七字节，恰好填满。 */
  Uart1Buffer_Printf("D");       /* 满队列应整条拒绝。 */
  Uart1Buffer_Poll();
  assert(hostUsart1.TDR == 'G');
  Uart1Buffer_Printf("WRAP");
  Uart1Buffer_Poll();
  assert(hostUsart1.TDR == 'P');
  Uart1Buffer_Printf("DROP_ON_RESET");
  Uart1Buffer_Init();
  hostUsart1.TDR = 0xAA;
  Uart1Buffer_Poll();
  assert(hostUsart1.TDR == 0xAA);
  puts("ok uart1 buffer");
  return 0;
}
