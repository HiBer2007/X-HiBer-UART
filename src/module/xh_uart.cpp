/**
 * @file    xh_uart.cpp
 * @brief   X-HiBer-UART 模块层：端口注册表与统一读写语义。
 *
 * 当前实现：USART 发送通道（BSP 轮询）+ 端口注册/查找/统计。
 * 接收环形缓冲与 USB CDC 后端在后续迭代补齐（接口已固定，调用方无感）。
 */
#include "xh_uart.hpp"

#include "xh_ring.h"
#include "xh_uart_bsp.h"

#include <cstring>

namespace {

constexpr uint32_t kMaxPorts = 8u;
constexpr uint16_t kDefaultRxSize = 512u;
constexpr uint16_t kDefaultTxSize = 512u;
constexpr uint32_t kNameMax = 24u;
constexpr uint16_t kRxArenaBytes = 4096u; /* 8 端口 × 512B 接收环 */

struct PortImpl {
  bool used;
  XH_UART_Kind kind;
  void *instance;
  uint32_t baud;
  char name[kNameMax];
  XH_UART_Stats stats;
  XH_Base_ByteRing rx_ring;
  XH_UART_TransferMode rx_mode;
  XH_UART_TransferMode tx_mode;
};

PortImpl s_ports[kMaxPorts];
uint8_t s_rx_arena[kRxArenaBytes];
uint16_t s_rx_arena_used;
uint32_t s_port_count;
bool s_initialized;

void CopyName(char *dst, const char *src)
{
  uint32_t i = 0u;
  if (src != nullptr) {
    for (; (i + 1u < kNameMax) && (src[i] != '\0'); ++i) {
      dst[i] = src[i];
    }
  }
  dst[i] = '\0';
}

PortImpl *AsPort(void *port)
{
  auto *p = static_cast<PortImpl *>(port);
  if ((p == nullptr) || !p->used) {
    return nullptr;
  }
  return p;
}

}  // namespace

const char *XH_UART_Version(void)
{
  return "0.1.0";
}

XH_Status UartInit(void)
{
  std::memset(s_ports, 0, sizeof(s_ports));
  s_rx_arena_used = 0u;
  s_port_count = 0u;
  s_initialized = true;
  return XH_STATUS_OK;
}

XH_Status UartStart(void)
{
  return s_initialized ? XH_STATUS_OK : XH_STATUS_STATE_ERR;
}

XH_Status UartRegister(const XH_UART_PortCfg *cfg, void **out)
{
  if (out != nullptr) {
    *out = nullptr;
  }
  if (!s_initialized || (cfg == nullptr) || (cfg->instance == nullptr)) {
    return XH_STATUS_ARG_ERR;
  }
  if (s_port_count >= kMaxPorts) {
    return XH_STATUS_FULL;
  }
  if ((cfg->kind != XH_UART_KIND_USART) && (cfg->kind != XH_UART_KIND_USB_CDC_ST)) {
    return XH_STATUS_NOT_SUPPORT;
  }

  PortImpl &port = s_ports[s_port_count];
  std::memset(&port, 0, sizeof(port));
  port.used = true;
  port.kind = cfg->kind;
  port.instance = cfg->instance;
  port.baud = cfg->baud;
  CopyName(port.name, (cfg->name != nullptr) ? cfg->name : "uart");
  (void)cfg->tx_size;
  (void)cfg->use_ccm;

  /* 接收环形缓冲：容量向上取到 2 的幂，供无锁 SPSC 环使用 */
  uint32_t want = (cfg->rx_size != 0u) ? cfg->rx_size : kDefaultRxSize;
  uint32_t cap = 2u;
  while (cap < want) {
    cap <<= 1u;
  }
  if ((s_rx_arena_used + cap) > kRxArenaBytes) {
    port.used = false;
    return XH_STATUS_NO_MEM;
  }
  uint8_t *mem = &s_rx_arena[s_rx_arena_used];
  s_rx_arena_used = static_cast<uint16_t>(s_rx_arena_used + cap);
  if (XH_Base_ByteRingInit(&port.rx_ring, mem, cap) != XH_STATUS_OK) {
    port.used = false;
    return XH_STATUS_INIT_ERR;
  }

  if (cfg->kind == XH_UART_KIND_USART) {
    XH_Status st = XH_UART_BSP_UsartEnable(port.instance, cfg->baud);
    if (st == XH_STATUS_OK) {
      /* 接收在 Init 阶段就挂好 IT/DMA 通道，绝不把搬字节留给 Poll */
      st = XH_UART_BSP_UsartStartRx(port.instance, cfg->rx_mode, &port.rx_mode);
    }
    if (st != XH_STATUS_OK) {
      port.used = false;
      return st;
    }
    /* 发送方式由 BSP 按 CubeMX 实际生成的 DMA 通道解析：AUTO 优先 DMA，
       要 DMA 但没有 TX DMA 配置则明确报错，绝不静默降级到轮询。 */
    XH_UART_TransferMode eff_tx = XH_UART_MODE_IT;
    {
      const XH_Status tx_st =
          XH_UART_BSP_UsartResolveTx(port.instance, cfg->tx_mode, &eff_tx);
      if (tx_st != XH_STATUS_OK) {
        port.used = false;
        return tx_st;
      }
    }
    port.tx_mode = eff_tx;
  } else {
    const XH_Status st = XH_UART_BSP_UsbCdcStEnable(port.instance);
    if (st != XH_STATUS_OK) {
      port.used = false;
      return st;
    }
  }

  ++s_port_count;
  if (out != nullptr) {
    *out = &port;
  }
  return XH_STATUS_OK;
}

void *XH_UART_PortFind(const char *name)
{
  if ((name == nullptr) || !s_initialized) {
    return nullptr;
  }
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    if (std::strcmp(s_ports[i].name, name) == 0) {
      return &s_ports[i];
    }
  }
  return nullptr;
}

uint32_t UartRead(void *port, void *data, uint32_t len, uint32_t timeout_ms)
{
  (void)timeout_ms;
  PortImpl *p = AsPort(port);
  if ((p == nullptr) || (data == nullptr) || (len == 0u)) {
    return 0u;
  }
  return XH_Base_ByteRingRead(&p->rx_ring, data, len);
}

uint32_t UartWrite(void *port, const void *data, uint32_t len, uint32_t timeout_ms)
{
  (void)timeout_ms;
  PortImpl *p = AsPort(port);
  if ((p == nullptr) || (data == nullptr) || (len == 0u)) {
    return 0u;
  }
  const uint32_t chunk = (len > 0xFFFFu) ? 0xFFFFu : len;
  XH_Status st;
  if (p->kind == XH_UART_KIND_USART) {
    st = XH_UART_BSP_UsartStartTx(p->instance, static_cast<const uint8_t *>(data),
                                  static_cast<uint16_t>(chunk), p->tx_mode);
  } else {
    st = XH_UART_BSP_UsbCdcStartTx(static_cast<const uint8_t *>(data),
                                   static_cast<uint16_t>(chunk));
  }
  if (st != XH_STATUS_OK) {
    p->stats.tx_dropped += chunk;
    return 0u;
  }
  p->stats.tx_bytes += chunk;
  return chunk;
}

XH_Status UartFlush(void *port, uint32_t timeout_ms)
{
  (void)timeout_ms;
  /* 发送为同步轮询：Write 返回即已发完 */
  return (AsPort(port) != nullptr) ? XH_STATUS_OK : XH_STATUS_PTR_NULL;
}

void UartPoll(void)
{
  /* 只允许软件侧处理。硬件收发一律由 IT/DMA 回调驱动（PLAN §9.1.0），
     这里不做任何「取字节」动作——轮询接收在 RTOS 下必然丢数据。 */
}

void UartOnRxData(void *instance, const uint8_t *data, uint32_t len)
{
  if (!s_initialized || (instance == nullptr) || (data == nullptr) || (len == 0u)) {
    return;
  }
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    PortImpl &p = s_ports[i];
    if (!p.used || (p.instance != instance)) {
      continue;
    }
    const uint32_t written = XH_Base_ByteRingWrite(&p.rx_ring, data, len);
    if (written < len) {
      p.stats.rx_dropped += (len - written);
    }
    p.stats.rx_bytes += written;
    return;
  }
}

void UartUsbCdcOnReceive(const uint8_t *data, uint32_t len)
{
  if (!s_initialized || (data == nullptr) || (len == 0u)) {
    return;
  }
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    PortImpl &p = s_ports[i];
    if (!p.used || (p.kind != XH_UART_KIND_USB_CDC_ST)) {
      continue;
    }
    const uint32_t written = XH_Base_ByteRingWrite(&p.rx_ring, data, len);
    if (written < len) {
      p.stats.rx_dropped += (len - written);
    }
    p.stats.rx_bytes += written;
    return;
  }
}
XH_Status UartGetModes(void *port, XH_UART_TransferMode *rx_mode,
                           XH_UART_TransferMode *tx_mode)
{
  PortImpl *p = AsPort(port);
  if (p == nullptr) {
    return XH_STATUS_ARG_ERR;
  }
  if (rx_mode != nullptr) {
    *rx_mode = p->rx_mode;
  }
  if (tx_mode != nullptr) {
    *tx_mode = p->tx_mode;
  }
  return XH_STATUS_OK;
}

XH_Status UartGetStats(void *port, XH_UART_Stats *out)
{
  PortImpl *p = AsPort(port);
  if (out == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  if (p == nullptr) {
    return XH_STATUS_ARG_ERR;
  }
  *out = p->stats;
  return XH_STATUS_OK;
}

// ===========================================================================
// 权威接口（C++）：XH::UART
// ===========================================================================
namespace XH {
namespace UART {

XH_Status Core::Init() { return UartInit(); }
XH_Status Core::Start() { return UartStart(); }
void Core::Poll() { UartPoll(); }
void Core::OnUsbCdcReceive(const uint8_t *data, uint32_t len) { UartUsbCdcOnReceive(data, len); }

XH_Status Port::Register(const XH_UART_PortCfg *cfg, Port *out)
{
  void *handle = nullptr;
  const XH_Status st = UartRegister(cfg, &handle);
  if (out != nullptr) {
    out->handle_ = (st == XH_STATUS_OK) ? handle : nullptr;
  }
  return st;
}

uint32_t Port::Read(void *data, uint32_t len, uint32_t timeout_ms)
{
  return UartRead(handle_, data, len, timeout_ms);
}

uint32_t Port::Write(const void *data, uint32_t len, uint32_t timeout_ms)
{
  return UartWrite(handle_, data, len, timeout_ms);
}

XH_Status Port::Flush(uint32_t timeout_ms) { return UartFlush(handle_, timeout_ms); }

XH_Status Port::Modes(XH_UART_TransferMode *rx_mode, XH_UART_TransferMode *tx_mode)
{
  return UartGetModes(handle_, rx_mode, tx_mode);
}

XH_Status Port::Stats(XH_UART_Stats *out) { return UartGetStats(handle_, out); }

}  // namespace UART
}  // namespace XH

// ===========================================================================
// C 兼容层：只做转调
// ===========================================================================
extern "C" {

XH_Status XH_UART_Init(void) { return XH::UART::Core::Init(); }
XH_Status XH_UART_Start(void) { return XH::UART::Core::Start(); }
void XH_UART_Poll(void) { XH::UART::Core::Poll(); }
void XH_UART_UsbCdcOnReceive(const uint8_t *data, uint32_t len) {
  XH::UART::Core::OnUsbCdcReceive(data, len);
}
void XH_UART_OnRxData(void *instance, const uint8_t *data, uint32_t len) {
  UartOnRxData(instance, data, len);
}

XH_Status XH_UART_Register(const XH_UART_PortCfg *cfg, void **out)
{
  XH::UART::Port port;
  const XH_Status st = XH::UART::Port::Register(cfg, &port);
  if (out != nullptr) {
    *out = port.Handle();
  }
  return st;
}

uint32_t XH_UART_Read(void *port, void *data, uint32_t len, uint32_t timeout_ms) {
  return XH::UART::Port(port).Read(data, len, timeout_ms);
}

uint32_t XH_UART_Write(void *port, const void *data, uint32_t len, uint32_t timeout_ms) {
  return XH::UART::Port(port).Write(data, len, timeout_ms);
}

XH_Status XH_UART_Flush(void *port, uint32_t timeout_ms) {
  return XH::UART::Port(port).Flush(timeout_ms);
}

XH_Status XH_UART_GetModes(void *port, XH_UART_TransferMode *rx_mode,
                           XH_UART_TransferMode *tx_mode) {
  return XH::UART::Port(port).Modes(rx_mode, tx_mode);
}

XH_Status XH_UART_GetStats(void *port, XH_UART_Stats *out) {
  return XH::UART::Port(port).Stats(out);
}

}  // extern "C"