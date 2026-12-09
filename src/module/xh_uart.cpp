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
constexpr uint16_t kRxArenaBytes = 8192u;
constexpr uint16_t kUsbRxSize = 2048u; /* USB CDC 突发包远大于串口 */ /* 8 端口 × 512B 接收环 */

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
  /* 发送环：DMA/IT 是异步的，必须有一块常驻缓冲在传输期间保持有效。
     直接用调用者的栈缓冲会读到脏数据（实测会让整机变慢、丢包）。 */
  uint8_t *tx_mem;
  uint32_t tx_cap;
  volatile uint32_t tx_head;
  volatile uint32_t tx_tail;
  volatile bool tx_busy;
  uint32_t tx_chunk;
};

PortImpl s_ports[kMaxPorts];

/* 发送路径取证（可用 SWD 直接读，不依赖串口）：
   记录每次真正交给 HAL 的缓冲偏移、长度与前几个字节，
   用于区分「环里已经是脏数据」还是「环里数据正确、传输环节出错」。
   默认关闭（热路径零开销）：需要时用 -DXH_UART_TX_TRACE=1 打开。 */
#ifndef XH_UART_TX_TRACE
#define XH_UART_TX_TRACE 0
#endif

#if XH_UART_TX_TRACE
extern "C" {
struct XhUartTxTrace
{
  volatile uint32_t pump_calls;    /* PumpTx 被调用次数 */
  volatile uint32_t chunks_started;/* 成功启动的传输段数 */
  volatile uint32_t start_failed;  /* HAL 拒绝启动次数 */
  volatile uint32_t last_offset;   /* 最近一段在环内的偏移 */
  volatile uint32_t last_len;      /* 最近一段长度 */
  volatile uint32_t last_head[2];  /* 最近一段前 8 字节（原样拷贝） */
  volatile uint32_t last_ok;       /* 最近一次启动是否成功 */
  volatile uint32_t cplt_calls;    /* 完成回调次数 */
  volatile uint32_t tail_now;      /* 当前 tail */
  volatile uint32_t head_now;      /* 当前 head */
};
XhUartTxTrace g_xh_uart_tx_trace;
}
#else
#define XH_UART_TRACE_STMT(stmt) ((void)0)
#endif
uint8_t s_rx_arena[kRxArenaBytes];
uint16_t s_rx_arena_used;
constexpr uint16_t kTxArenaBytes = 4096u; /* 8 端口 × 512B 发送环 */
uint8_t s_tx_arena[kTxArenaBytes];
uint16_t s_tx_arena_used;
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

/** @brief 从发送环里取一段连续数据启动一次传输；传输中或没数据则什么都不做。 */
void PumpTx(PortImpl *p)
{
  if ((p == nullptr) || !p->used || (p->kind != XH_UART_KIND_USART)) {
    return;
  }
  if (p->tx_busy || (p->tx_mem == nullptr)) {
    return;
  }
  if (p->tx_head == p->tx_tail) {
    return;
  }
  /* 只取从 tail 到环尾的连续段，保证交给 DMA 的缓冲是一段连续内存 */
  uint32_t chunk = (p->tx_head > p->tx_tail) ? (p->tx_head - p->tx_tail)
                                             : (p->tx_cap - p->tx_tail);
  if (chunk == 0u) {
    p->tx_tail = 0u;
    chunk = p->tx_head;
  }
  if (chunk > 0xFFFFu) {
    chunk = 0xFFFFu;
  }
  /* busy/chunk 必须与入队侧互斥：否则任务侧可能在本函数置 busy 前后插入数据，
     造成「已置 busy 但 chunk 未更新」这类不一致，后续按陈旧长度发送。 */
  const uint32_t irq = XH_IrqSave();
  const XH_Status st = XH_UART_BSP_UsartStartTx(
      p->instance, p->tx_mem + p->tx_tail, static_cast<uint16_t>(chunk), p->tx_mode);
  /* 取证：把即将发送的段原样记下来（长度与前 8 字节） */
#if XH_UART_TX_TRACE
  g_xh_uart_tx_trace.pump_calls++;
  g_xh_uart_tx_trace.last_offset = p->tx_tail;
  g_xh_uart_tx_trace.last_len = chunk;
  {
    const uint8_t *b = p->tx_mem + p->tx_tail;
    uint32_t w0 = 0u;
    uint32_t w1 = 0u;
    for (uint32_t k = 0u; k < 4u; ++k) {
      w0 |= (static_cast<uint32_t>(b[k]) << (8u * k));
    }
    for (uint32_t k = 4u; (k < 8u) && (k < chunk); ++k) {
      w1 |= (static_cast<uint32_t>(b[k]) << (8u * (k - 4u)));
    }
    g_xh_uart_tx_trace.last_head[0] = w0;
    g_xh_uart_tx_trace.last_head[1] = w1;
  }
  g_xh_uart_tx_trace.head_now = p->tx_head;
  g_xh_uart_tx_trace.tail_now = p->tx_tail;
#endif
  if (st == XH_STATUS_OK) {
    p->tx_busy = true;
    p->tx_chunk = chunk;
#if XH_UART_TX_TRACE
    g_xh_uart_tx_trace.chunks_started++;
    g_xh_uart_tx_trace.last_ok = 1u;
#endif
  } else {
#if XH_UART_TX_TRACE
    g_xh_uart_tx_trace.start_failed++;
    g_xh_uart_tx_trace.last_ok = 0u;
#endif
  }
  XH_IrqRestore(irq);
  /* 失败（HAL 忙）就留在环里，下一次 Poll/Write 再试 */
}

/** @brief 取空闲容量的字节数。 */
uint32_t TxFree(const PortImpl *p)
{
  if ((p == nullptr) || (p->tx_mem == nullptr) || (p->tx_cap == 0u)) {
    return 0u;
  }
  if (p->tx_head >= p->tx_tail) {
    return p->tx_cap - (p->tx_head - p->tx_tail) - 1u;
  }
  return p->tx_tail - p->tx_head - 1u;
}

}  // namespace

const char *XH_UART_v1_Version(void)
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
  const uint32_t def_size =
      (cfg->kind == XH_UART_KIND_USB_CDC_ST) ? kUsbRxSize : kDefaultRxSize;
  uint32_t want = (cfg->rx_size != 0u) ? cfg->rx_size : def_size;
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

  /* 发送环：异步通道（USART 的 DMA/IT、USB CDC 的 CDC_Transmit_FS）在传输期间
     必须有一块常驻缓冲，不能直接引用调用者的栈缓冲。两种端口共用同一套环。 */
  if (s_tx_arena_used + kDefaultTxSize <= kTxArenaBytes) {
    port.tx_mem = &s_tx_arena[s_tx_arena_used];
    port.tx_cap = kDefaultTxSize;
    port.tx_head = 0u;
    port.tx_tail = 0u;
    port.tx_busy = false;
    port.tx_chunk = 0u;
    s_tx_arena_used = static_cast<uint16_t>(s_tx_arena_used + kDefaultTxSize);
  } else {
    port.used = false;
    return XH_STATUS_NO_MEM;
  }

  ++s_port_count;
  if (out != nullptr) {
    *out = &port;
  }
  return XH_STATUS_OK;
}

void *XH_UART_v1_PortFind(const char *name)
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
  if (p->kind == XH_UART_KIND_USB_CDC_ST) {
    /* USB CDC：CDC_Transmit_FS 在上一包未发完时返回 USBD_BUSY，而上一包的完成
       由 USB 中断推进（实测 USBD_CDC_DataIn 正常触发）。因此这里做**有界重试**：
       一小段忙等通常就够等到上一包发完，让一整行日志能连续发出去，而不是每个
       Log() 片段都丢掉。重试有上限，不会长期阻塞线程。 */
    /* 每次只提交 ≤64 字节（USB FS 单包上限）：这样一笔传输只需一次 IN 完成即可收尾，
       不依赖栈内多包链式续发（实测链式续发会长时间停在"进行中"）。
       整段数据按 64 字节步进，每步做有界重试。 */
    const uint8_t *src = static_cast<const uint8_t *>(data);
    uint32_t sent = 0u;
    while (sent < len) {
      uint32_t step = len - sent;
      if (step > 64u) {
        step = 64u;
      }
      bool ok = false;
      for (uint32_t retry = 0u; retry < 5u; ++retry) {
        if (XH_UART_BSP_UsbCdcStartTx(src + sent, static_cast<uint16_t>(step)) ==
            XH_STATUS_OK) {
          ok = true;
          break;
        }
        XH_OS_v1_Delay(1u); /* 一次 IN 传输是毫秒级，忙等微秒等于没等 */

      }
      if (!ok) {
        break;
      }
      sent += step;
    }
    if (sent < len) {
      p->stats.tx_dropped += (len - sent);
    }
    p->stats.tx_bytes += sent;
    return sent;
  }
  {
    /* USART：先塞进常驻发送环，再启动传输（异步通道不能直接引用调用者的缓冲）
       入队必须与中断侧的尾部推进互斥：发送完成中断会读 head 并推进 tail，
       若在任务上下文更新 head 时被中断打断，环的一致性就被破坏，
       线上表现是「文本里混进垃圾字节」。 */
    const uint8_t *src = static_cast<const uint8_t *>(data);
    uint32_t accepted = 0u;
    const uint32_t irq = XH_IrqSave();
    while (accepted < len) {
      const uint32_t free_bytes = TxFree(p);
      if (free_bytes == 0u) {
        break;
      }
      uint32_t room = p->tx_cap - p->tx_head;
      if (room > free_bytes) {
        room = free_bytes;
      }
      uint32_t n = len - accepted;
      if (n > room) {
        n = room;
      }
      for (uint32_t i = 0u; i < n; ++i) {
        /* 下标必须逐字节前进：此前写成 tx_mem[p->tx_head]，每个字节都覆盖
           同一格，导致一段里只剩最后一个字节有效，其余位置保留陈旧数据，
           线上表现为「单字节正常、整段只剩零散字符」。 */
        p->tx_mem[p->tx_head + i] = src[accepted + i];
      }
      p->tx_head = (p->tx_head + n) % p->tx_cap;
      accepted += n;
    }
    XH_IrqRestore(irq);
    PumpTx(p);
    if (accepted < len) {
      p->stats.tx_dropped += (len - accepted);
    }
    p->stats.tx_bytes += accepted;
    return accepted;
  }

  
}

XH_Status UartFlush(void *port, uint32_t timeout_ms)
{
  PortImpl *p = AsPort(port);
  if (p == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  const uint32_t start = XH_OS_v1_TickGet();
  for (;;) {
    PumpTx(p);
    if ((p->tx_head == p->tx_tail) && !p->tx_busy) {
      return XH_STATUS_OK;
    }
    if ((timeout_ms != XH_OS_WAIT_FOREVER) && ((XH_OS_v1_TickGet() - start) >= timeout_ms)) {
      return XH_STATUS_TIMEOUT;
    }
    XH_OS_v1_Delay(1u);
  }
}

void UartPoll(void)
{
  /* 只允许软件侧处理。硬件接收一律由 IT/DMA 回调驱动（PLAN §9.1.0），
     这里不做任何「取字节」动作——轮询接收在 RTOS 下必然丢数据。
     发送侧：BSP 在传输中会返回 BUSY，这里负责重试，把环里的数据推出去。 */
  if (!s_initialized) {
    return;
  }
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    PumpTx(&s_ports[i]);
  }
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

void UartUsbCdcOnTxComplete(void)
{
  if (!s_initialized) {
    return;
  }
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    PortImpl &p = s_ports[i];
    if (!p.used || (p.kind != XH_UART_KIND_USB_CDC_ST) || !p.tx_busy) {
      continue;
    }
    p.tx_tail = (p.tx_tail + p.tx_chunk) % p.tx_cap;
    p.tx_chunk = 0u;
    p.tx_busy = false;
    PumpTx(&p);
    return;
  }
}

void UartOnTxComplete(void *instance)
{
  if (!s_initialized || (instance == nullptr)) {
    return;
  }
  for (uint32_t i = 0u; i < s_port_count; ++i) {
    PortImpl &p = s_ports[i];
    if (!p.used || (p.instance != instance) || !p.tx_busy) {
      continue;
    }
    p.tx_tail = (p.tx_tail + p.tx_chunk) % p.tx_cap;
    p.tx_busy = false;
    p.tx_chunk = 0u;
    #if XH_UART_TX_TRACE
    g_xh_uart_tx_trace.cplt_calls++;
    g_xh_uart_tx_trace.tail_now = p.tx_tail;
#endif
    PumpTx(&p); /* 立刻续发下一段，不等下一次 Poll */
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
void Core::OnTxComplete(void *instance) { UartOnTxComplete(instance); }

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

XH_Status XH_UART_v1_Init(void) { return XH::UART::Core::Init(); }
XH_Status XH_UART_v1_Start(void) { return XH::UART::Core::Start(); }
void XH_UART_v1_Poll(void) { XH::UART::Core::Poll(); }
void XH_UART_v1_UsbCdcOnReceive(const uint8_t *data, uint32_t len) {
  XH::UART::Core::OnUsbCdcReceive(data, len);
}
void XH_UART_v1_OnRxData(void *instance, const uint8_t *data, uint32_t len) {
  UartOnRxData(instance, data, len);
}

void XH_UART_v1_OnTxComplete(void *instance) { XH::UART::Core::OnTxComplete(instance); }
void XH_UART_v1_UsbCdcOnTxComplete(void) { UartUsbCdcOnTxComplete(); }

XH_Status XH_UART_v1_Register(const XH_UART_PortCfg *cfg, void **out)
{
  XH::UART::Port port;
  const XH_Status st = XH::UART::Port::Register(cfg, &port);
  if (out != nullptr) {
    *out = port.Handle();
  }
  return st;
}

uint32_t XH_UART_v1_Read(void *port, void *data, uint32_t len, uint32_t timeout_ms) {
  return XH::UART::Port(port).Read(data, len, timeout_ms);
}

uint32_t XH_UART_v1_Write(void *port, const void *data, uint32_t len, uint32_t timeout_ms) {
  return XH::UART::Port(port).Write(data, len, timeout_ms);
}

XH_Status XH_UART_v1_Flush(void *port, uint32_t timeout_ms) {
  return XH::UART::Port(port).Flush(timeout_ms);
}

XH_Status XH_UART_v1_GetModes(void *port, XH_UART_TransferMode *rx_mode,
                           XH_UART_TransferMode *tx_mode) {
  return XH::UART::Port(port).Modes(rx_mode, tx_mode);
}

XH_Status XH_UART_v1_GetStats(void *port, XH_UART_Stats *out) {
  return XH::UART::Port(port).Stats(out);
}

}  // extern "C"
