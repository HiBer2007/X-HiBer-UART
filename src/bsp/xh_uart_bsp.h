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

/** @brief 使能 USART 硬件：按注册波特率重配。 */
XH_Status XH_UART_BSP_UsartEnable(void *huart, uint32_t baud);

/** @brief 挂接接收通道（IT 或 DMA）；effective 回填实际生效的方式。 */
XH_Status XH_UART_BSP_UsartStartRx(void *huart, XH_UART_TransferMode want,
                                   XH_UART_TransferMode *effective);

/** @brief 启动一次中断/DMA 发送（不阻塞）。 */
XH_Status XH_UART_BSP_UsartResolveTx(void *huart, XH_UART_TransferMode want,
                                      XH_UART_TransferMode *effective);
XH_Status XH_UART_BSP_UsartStartTx(void *huart, const uint8_t *data, uint16_t len,
                                    XH_UART_TransferMode mode);

/** @brief 中断分发：把 UART/DMA 事件转给模块层。 */
void XH_UART_BSP_UsartIrq(void *huart);

/** @brief ST USB Device CDC 后端发送（不阻塞）。 */
XH_Status XH_UART_BSP_UsbCdcStartTx(const uint8_t *data, uint16_t len);

/* USB CDC 发送诊断：attempts/ok/busy/last_ret，用于定位发送卡死 */
void XH_UART_BSP_UsbCdcTxDiag(uint32_t *attempts, uint32_t *ok, uint32_t *busy,
                              uint32_t *last_ret);

/** @brief ST USB Device CDC 后端：挂接接收/发送回调。 */
XH_Status XH_UART_BSP_UsbCdcStEnable(void *usb_device);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* XH_UART_BSP_H */