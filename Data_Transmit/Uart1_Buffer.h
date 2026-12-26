/**
  * @file    Uart1_Buffer.h
  * @brief   USART1 单主循环环形发送缓冲接口。
  */
#ifndef UART1_BUFFER_H
#define UART1_BUFFER_H                   /*!< 防止重复包含。 */

/**
 * @brief 上电时在 MX_USART1_UART_Init 后调用，将软件读写位置复位，丢弃尚未发送的旧文本。
 */
void Uart1Buffer_Init(void);

/**
 * @brief 主循环将队首字节送入 USART1。发送寄存器暂时忙时返回，下轮从同一位置继续。
 */
void Uart1Buffer_Poll(void);

/**
 * @brief 主循环格式化一条诊断文本并尝试整条入队。缓冲区剩余空间不足时丢弃本条。
 * @param[in] format 有效的 printf 格式串，后续可变参数须与格式匹配。
 * @note 单条最多入队 511 字节。调用方不能从本接口得到入队或串口发送完成状态。
 */
void Uart1Buffer_Printf(const char *format, ...)
    __attribute__((format(printf, 1, 2)));

#endif /* UART1_BUFFER_H */
