/**
 * @file    xh_uart.cpp
 * @brief   X-HiBer-UART 模块层：端口注册表、统一读写语义、缓冲管理。
 *
 * M0 阶段：接口骨架。M4 阶段实现 DMA+IDLE 接收、TX 排队、USB CDC 后端。
 */
#include "xh_uart.hpp"

const char *XH_UART_Version(void)
{
  return "0.1.0";
}

XH_Status XH_UART_Init(void)
{
  return XH_STATUS_NOT_SUPPORT;
}

XH_Status XH_UART_Start(void)
{
  return XH_STATUS_NOT_SUPPORT;
}

XH_Status XH_UART_Register(const XH_UART_PortCfg *cfg, void **out)
{
  (void)cfg;
  if (out != nullptr) {
    *out = nullptr;
  }
  return XH_STATUS_NOT_SUPPORT;
}

void *XH_UART_PortFind(const char *name)
{
  (void)name;
  return nullptr;
}

uint32_t XH_UART_Read(void *port, void *data, uint32_t len, uint32_t timeout_ms)
{
  (void)port;
  (void)data;
  (void)len;
  (void)timeout_ms;
  return 0u;
}

uint32_t XH_UART_Write(void *port, const void *data, uint32_t len, uint32_t timeout_ms)
{
  (void)port;
  (void)data;
  (void)len;
  (void)timeout_ms;
  return 0u;
}

XH_Status XH_UART_Flush(void *port, uint32_t timeout_ms)
{
  (void)port;
  (void)timeout_ms;
  return XH_STATUS_NOT_SUPPORT;
}

void XH_UART_Poll(void)
{
}

XH_Status XH_UART_GetStats(void *port, XH_UART_Stats *out)
{
  (void)port;
  if (out == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  *out = XH_UART_Stats{};
  return XH_STATUS_NOT_SUPPORT;
}