/**
 * @file    xh_uart_bsp.cpp
 * @brief   X-HiBer-UART 的 BSP 层（HAL1，STM32Cube HAL）。
 *
 * M0 阶段：骨架。M4 阶段实现 DMA 循环接收 + IDLE 中断、DMA 发送排队、
 * ST USB Device CDC 回调桥接。
 */
#include "xh_uart_bsp.h"

XH_Status XH_UART_BSP_UsartEnable(void *huart, uint32_t baud)
{
  (void)huart;
  (void)baud;
  return XH_STATUS_NOT_SUPPORT;
}

XH_Status XH_UART_BSP_UsartStartTx(void *huart, const uint8_t *data, uint16_t len)
{
  (void)huart;
  (void)data;
  (void)len;
  return XH_STATUS_NOT_SUPPORT;
}

void XH_UART_BSP_UsartIrq(void *huart)
{
  (void)huart;
}

XH_Status XH_UART_BSP_UsbCdcStEnable(void *usb_device)
{
  (void)usb_device;
  return XH_STATUS_NOT_SUPPORT;
}