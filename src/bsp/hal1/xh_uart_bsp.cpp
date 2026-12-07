/**
 * @file    xh_uart_bsp.cpp
 * @brief   X-HiBer-UART 的 BSP 层（HAL1，STM32Cube HAL）。
 *
 * 本阶段实现 USART 的发送通道（轮询）与硬件使能；
 * 接收侧（DMA + IDLE）与 ST USB Device CDC 桥接在后续迭代补齐。
 */
#include "xh_uart_bsp.h"

#include "main.h"

XH_Status XH_UART_BSP_UsartEnable(void *huart, uint32_t baud)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if (h == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  if (baud != 0u) {
    h->Init.BaudRate = baud;
    if (HAL_UART_Init(h) != HAL_OK) {
      return XH_STATUS_INIT_ERR;
    }
  }
  return XH_STATUS_OK;
}

XH_Status XH_UART_BSP_UsartStartTx(void *huart, const uint8_t *data, uint16_t len)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if ((h == nullptr) || (data == nullptr) || (len == 0u)) {
    return XH_STATUS_ARG_ERR;
  }
  /* 轮询发送：不依赖中断与 RTOS，任何配置下都能用。
     超时按波特率估算（10 位/字节 + 余量），最慢约 1 秒。 */
  const uint32_t baud = (h->Init.BaudRate != 0u) ? h->Init.BaudRate : 115200u;
  uint32_t timeout = (static_cast<uint32_t>(len) * 10u * 1000u) / baud + 20u;
  if (timeout > 1000u) {
    timeout = 1000u;
  }
  return (HAL_UART_Transmit(h, const_cast<uint8_t *>(data), len, timeout) == HAL_OK)
             ? XH_STATUS_OK
             : XH_STATUS_BUSY;
}

void XH_UART_BSP_UsartIrq(void *huart)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if (h != nullptr) {
    HAL_UART_IRQHandler(h);
  }
}

uint32_t XH_UART_BSP_UsartPollRx(void *huart, uint8_t *buf, uint16_t cap)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if ((h == nullptr) || (buf == nullptr) || (cap == 0u)) {
    return 0u;
  }
  /* 非阻塞取字节：超时 0 表示"有多少拿多少"。
     注意 HAL_UART_Receive 要求收满请求长度才返回，所以这里逐字节取，
     不能一次请求 64 字节（那样永远凑不满、永远返回超时）。 */
  uint32_t got = 0u;
  while (got < cap) {
    /* 超时退出后 HAL 可能把 RxState 留在非 READY，下一轮会一直 HAL_BUSY，
       表现为"只收到 1 个字节"。先兜底复位接收状态机。 */
    if (h->RxState != HAL_UART_STATE_READY) {
      (void)HAL_UART_AbortReceive(h);
    }
    if (HAL_UART_Receive(h, &buf[got], 1u, 0u) != HAL_OK) {
      break;
    }
    ++got;
  }
  return got;
}

XH_Status XH_UART_BSP_UsbCdcStEnable(void *usb_device)
{
  (void)usb_device;
  return XH_STATUS_NOT_SUPPORT;
}
