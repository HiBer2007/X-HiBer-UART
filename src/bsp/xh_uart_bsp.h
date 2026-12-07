/**
 * @file    xh_uart_bsp.h
 * @brief   X-HiBer-UART BSP 内部接口（HAL1/HAL2 必须提供相同符号）。
 */
#ifndef XH_UART_BSP_H
#define XH_UART_BSP_H

#include "xh_uart.hpp"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 使能 USART 硬件：时钟、GPIO、DMA、IDLE 中断、启动接收。 */
XH_Status XH_UART_BSP_UsartEnable(void *huart, uint32_t baud);

/** @brief 启动一次 DMA 发送。 */
XH_Status XH_UART_BSP_UsartStartTx(void *huart, const uint8_t *data, uint16_t len);

/** @brief 中断分发：把 UART/DMA 事件转给模块层。 */
void XH_UART_BSP_UsartIrq(void *huart);

/** @brief 非阻塞取已到达的字节；返回实际字节数（0 表示暂无）。 */
uint32_t XH_UART_BSP_UsartPollRx(void *huart, uint8_t *buf, uint16_t cap);

/** @brief ST USB Device CDC 后端：挂接接收/发送回调。 */
XH_Status XH_UART_BSP_UsbCdcStEnable(void *usb_device);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* XH_UART_BSP_H */