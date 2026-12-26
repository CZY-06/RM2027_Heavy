/**
  * @file    Uart1_Buffer.c
  * @brief   USART1 文本整帧入队和非阻塞轮询发送。
  */
#include "Uart1_Buffer.h"
#include "usart.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define UART1_TX_BUFFER_SIZE 4096U       /*!< USART1 发送环形缓冲容量，字节。 */
#define UART1_TEXT_BUFFER_SIZE 512U      /*!< 单条格式化文本最大容量，字节。 */

static uint8_t txBuffer[UART1_TX_BUFFER_SIZE];

static uint16_t txHead;

static uint16_t txTail;


/** @brief 仅清空软件队列，USART1 硬件配置由 Core/Src/usart.c 管理。 */
void Uart1Buffer_Init(void)
{
  txHead = 0U;

  txTail = 0U;
}


/** @brief 将文本整条加入队列，剩余空间不足时丢弃本条。 */
static void PushText(const char *text, size_t length)
{
  const unsigned used = (unsigned)((txHead + UART1_TX_BUFFER_SIZE - txTail) %
                                   UART1_TX_BUFFER_SIZE);

  if (length > UART1_TX_BUFFER_SIZE - 1U - used)
  {
    return;
  }

  for (size_t i = 0U; i < length; ++i)
  {
    txBuffer[txHead] = (uint8_t)text[i];

    txHead = (uint16_t)((txHead + 1U) % UART1_TX_BUFFER_SIZE);
  }
}


/** @brief 格式化诊断文本，超长时截断至临时文本缓冲区容量。 */
void Uart1Buffer_Printf(const char *format, ...)
{
  char text[UART1_TEXT_BUFFER_SIZE];

  va_list arguments;

  va_start(arguments, format);

  int length = vsnprintf(text, sizeof text, format, arguments);

  va_end(arguments);

  if (length <= 0)
  {
    return;
  }

  if (length >= (int)sizeof text)
  {
    length = (int)sizeof text - 1;
  }

  PushText(text, (size_t)length);
}


/** @brief 只在发送寄存器可写时提交字节，不阻塞等待外设。 */
void Uart1Buffer_Poll(void)
{
  while (txTail != txHead && (USART1->ISR & USART_ISR_TXE_TXFNF) != 0U)
  {
    USART1->TDR = txBuffer[txTail];

    txTail = (uint16_t)((txTail + 1U) % UART1_TX_BUFFER_SIZE);
  }
}
