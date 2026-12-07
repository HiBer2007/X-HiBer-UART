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
constexpr uint16_t kPollChunk = 64u;      /* 每次 Poll 每端口最多取的字节数 */

struct PortImpl {
  bool used;
  XH_UART_Kind kind;
  void *instance;
  uint32_t baud;
  char name[kNameMax];
  XH_UART_Stats stats;
  XH_Base_ByteRing rx_ring;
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

XH_Status XH_UART_Init(void)
{
  std::memset(s_ports, 0, sizeof(s_ports));
  s_rx_arena_used = 0u;
  s_port_count = 0u;
  s_initialized = true;
  return XH_STATUS_OK;
}

XH_Status XH_UART_Start(void)
{
  return s_initialized ? XH_STATUS_OK : XH_STATUS_STATE_ERR;
}

XH_Status XH_UART_Register(const XH_UART_PortCfg *cfg, void **out)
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
    const XH_Status st = XH_UART_BSP_UsartEnable(port.instance, cfg->baud);
    if (st != XH_STATUS_OK) {
      port.used = false;
      return st;
    }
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

uint32_t XH_UART_Read(void *port, void *data, uint32_t len, uint32_t timeout_ms)
{
  (void)timeout_ms;
  PortImpl *p = AsPort(port);
  if ((p == nullptr) || (data == nullptr) || (len == 0u)) {
    return 0u;
  }
  const uint32_t got = XH_Base_ByteRingRead(&p->rx_ring, data, len);
  p->stats.rx_bytes += got;
  return got;
}

uint32_t XH_UART_Write(void *port, const void *data, uint32_t len, uint32_t timeout_ms)
{
  (void)timeout_ms;
  PortImpl *p = AsPort(port);
  if ((p == nullptr) || (data == nullptr) || (len == 0u)) {
    return 0u;
  }
  if (p->kind != XH_UART_KIND_USART) {
    return 0u; /* USB CDC 后端待补齐 */
  }
  const uint32_t chunk = (len > 0xFFFFu) ? 0xFFFFu : len;
  const XH_Status st = XH_UART_BSP_UsartStartTx(
      p->instance, static_cast<const uint8_t *>(data), static_cast<uint16_t>(chunk));
  if (st != XH_STATUS_OK) {
    p->stats.tx_dropped += chunk;
    return 0u;
  }
  p->stats.tx_bytes += chunk;
  return chunk;
}

XH_Status XH_UART_Flush(void *port, uint32_t timeout_ms)
{
  (void)timeout_ms;
  /* 发送为同步轮询：Write 返回即已发完 */
  return (AsPort(port) != nullptr) ? XH_STATUS_OK : XH_STATUS_PTR_NULL;
}

void XH_UART_Poll(void)
{
  if (!s_initialized) {
    return;
  }
  /* 把已到达的字节搬进接收环。DMA+IDLE 接入后这里换成中断侧写入。 */
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    PortImpl &p = s_ports[i];
    if (!p.used || (p.kind != XH_UART_KIND_USART)) {
      continue;
    }
    uint8_t chunk[kPollChunk];
    const uint32_t got =
        XH_UART_BSP_UsartPollRx(p.instance, chunk, static_cast<uint16_t>(sizeof(chunk)));
    if (got == 0u) {
      continue;
    }
    const uint32_t written = XH_Base_ByteRingWrite(&p.rx_ring, chunk, got);
    if (written < got) {
      p.stats.rx_dropped += (got - written);
    }
  }
}

XH_Status XH_UART_GetStats(void *port, XH_UART_Stats *out)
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
