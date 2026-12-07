/**
 * @file    xh_uart.hpp
 * @brief   X-HiBer-UART 的权威接口（C++）。
 *
 * 这是**默认接口**：用户与其余 X-HiBer 库都直接用这里的类。
 * `xh_uart.h` 里的 C 函数是浅封装兼容层，转调这些类。
 *
 * 统一视图：USART/UART 与 USB CDC 用同一套 `Port` 接口，差别只在注册时的 `kind`。
 * 约定：无虚函数、无异常、无 RTTI、无动态分配；端口句柄内嵌在对象里。
 */
#ifndef XH_UART_HPP
#define XH_UART_HPP

#include "xh_uart.h"

namespace XH {
namespace UART {
/** @brief 当前默认 API 版本；将来加 v2 时把 inline 从 v1 换成 v2 即可切换默认版本。 */
inline namespace v1 {

/** @brief UART 子系统（初始化、启动、泵）。 */
class Core {
 public:
  static XH_Status Init();
  static XH_Status Start();
  /** @brief 周期泵：处理发送队列与 USB CDC 等无中断来源的端口。 */
  static void Poll();
  /** @brief USB CDC 收到数据时由 usbd_cdc_if.c 调用。 */
  static void OnUsbCdcReceive(const uint8_t *data, uint32_t len);
  /** @brief 发送完成时由 BSP 调用，推进常驻发送环。 */
  static void OnTxComplete(void *instance);
};

/** @brief 一个逻辑端口（USART/UART 或 USB CDC）。 */
class Port {
 public:
  Port() = default;
  explicit Port(void *handle) : handle_(handle) {}

  /** @brief 注册端口；cfg->kind 决定是 USART 还是 USB CDC。 */
  static XH_Status Register(const XH_UART_PortCfg *cfg, Port *out);

  /** @brief 读数据，返回实际字节数；timeout_ms=0 为非阻塞。 */
  uint32_t Read(void *data, uint32_t len, uint32_t timeout_ms = 0u);

  /** @brief 写数据，返回实际写入字节数。 */
  uint32_t Write(const void *data, uint32_t len, uint32_t timeout_ms = 0u);

  /** @brief 等待发送队列排空。 */
  XH_Status Flush(uint32_t timeout_ms);

  /** @brief 查询该端口实际生效的收发模式（AUTO 解析后的结果）。 */
  XH_Status Modes(XH_UART_TransferMode *rx_mode, XH_UART_TransferMode *tx_mode);

  XH_Status Stats(XH_UART_Stats *out);

  void *Handle() const { return handle_; }
  explicit operator bool() const { return handle_ != nullptr; }

 private:
  void *handle_ = nullptr;
};

}  // namespace v1
}  // namespace UART
}  // namespace XH

#endif /* XH_UART_HPP */
