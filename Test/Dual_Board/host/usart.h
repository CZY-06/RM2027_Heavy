#ifndef HOST_USART_H
#define HOST_USART_H  /*!< 防止重复包含 usart.h。 */
#include <stdint.h>
typedef struct { uint32_t ISR; uint32_t TDR; } HostUsart;
extern HostUsart hostUsart1;
#define USART1 (&hostUsart1)  /*!< 主机测试使用的模拟 USART1 寄存器地址。 */
#define USART_ISR_TXE_TXFNF 1U  /*!< 主机测试模拟的发送寄存器可写标志，置位时可写入下一字节。 */
#endif
