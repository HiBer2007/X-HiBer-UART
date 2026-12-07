/**
 * @file    xh_uart_bsp.cpp
 * @brief   X-HiBer-UART 的 BSP 层（HAL1，STM32Cube HAL）。
 *
 * IO 模式铁律（PLAN §9.1.0）：本层**不做任何硬件轮询收发**。
 * 接收在 Init 阶段就挂上 IT 或 DMA 通道，回调里只写环形缓冲并重新挂起；
 * 具体走 IT 还是 DMA 由用户在 PortCfg 里声明，这里只负责挂接。
 */
#include "xh_uart_bsp.h"

#include "main.h"
#include "usbd_cdc_if.h"

namespace {

constexpr uint16_t kDmaRxBufBytes = 256u;

uint8_t s_rx_byte;                 /**< IT 模式单字节落点 */
uint8_t s_dma_rx_buf[kDmaRxBufBytes]; /**< DMA 模式落点（主 RAM，DMA 可达） */
void *s_rx_owner;                  /**< 当前占用接收通道的 huart */
XH_UART_TransferMode s_rx_mode;

/** 重新挂起接收：只在 ISR/回调里调用。 */
void RearmRx(void)
{
  auto *h = static_cast<UART_HandleTypeDef *>(s_rx_owner);
  if (h == nullptr) {
    return;
  }
  if (s_rx_mode == XH_UART_MODE_DMA) {
    (void)HAL_UARTEx_ReceiveToIdle_DMA(h, s_dma_rx_buf, kDmaRxBufBytes);
  } else {
    (void)HAL_UART_Receive_IT(h, &s_rx_byte, 1u);
  }
}

}  // namespace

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

XH_Status XH_UART_BSP_UsartStartRx(void *huart, XH_UART_TransferMode want,
                                   XH_UART_TransferMode *effective)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if (h == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  if (want == XH_UART_MODE_POLLING) {
    /* 轮询接收在 RTOS 下必然丢数据，本层直接拒绝 */
    return XH_STATUS_NOT_SUPPORT;
  }
  XH_UART_TransferMode eff = want;
  if (want == XH_UART_MODE_AUTO) {
    /* AUTO 只在 DMA 与 IT 之间选，绝不降级到轮询 */
    eff = (h->hdmarx != nullptr) ? XH_UART_MODE_DMA : XH_UART_MODE_IT;
  } else if ((want == XH_UART_MODE_DMA) && (h->hdmarx == nullptr)) {
    /* 用户要 DMA 但 CubeMX 没生成 DMA 配置：明确报错，不静默替换 */
    return XH_STATUS_NOT_SUPPORT;
  }
  s_rx_owner = huart;
  s_rx_mode = eff;
  if (effective != nullptr) {
    *effective = eff;
  }
  RearmRx();
  return XH_STATUS_OK;
}

XH_Status XH_UART_BSP_UsartResolveTx(void *huart, XH_UART_TransferMode want,
                                     XH_UART_TransferMode *effective)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if (h == nullptr) {
    return XH_STATUS_PTR_NULL;
  }
  if (want == XH_UART_MODE_POLLING) {
    /* 轮询发送会阻塞调用线程，本层直接拒绝 */
    return XH_STATUS_NOT_SUPPORT;
  }
  XH_UART_TransferMode eff = want;
  if (want == XH_UART_MODE_AUTO) {
    eff = (h->hdmatx != nullptr) ? XH_UART_MODE_DMA : XH_UART_MODE_IT;
  } else if ((want == XH_UART_MODE_DMA) && (h->hdmatx == nullptr)) {
    /* 用户要 DMA 但 CubeMX 没生成 TX DMA 配置：明确报错，不静默替换 */
    return XH_STATUS_NOT_SUPPORT;
  }
  if (effective != nullptr) {
    *effective = eff;
  }
  return XH_STATUS_OK;
}

XH_Status XH_UART_BSP_UsartStartTx(void *huart, const uint8_t *data, uint16_t len,
                                   XH_UART_TransferMode mode)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if ((h == nullptr) || (data == nullptr) || (len == 0u)) {
    return XH_STATUS_ARG_ERR;
  }
  /* 不阻塞调用线程：HAL 在发送期间返回 HAL_BUSY，模块层在 Poll 里重试。 */
  const HAL_StatusTypeDef st = (mode == XH_UART_MODE_DMA)
                                   ? HAL_UART_Transmit_DMA(h, const_cast<uint8_t *>(data), len)
                                   : HAL_UART_Transmit_IT(h, const_cast<uint8_t *>(data), len);
  return (st == HAL_OK) ? XH_STATUS_OK : XH_STATUS_BUSY;
}

void XH_UART_BSP_UsartIrq(void *huart)
{
  auto *h = static_cast<UART_HandleTypeDef *>(huart);
  if (h != nullptr) {
    HAL_UART_IRQHandler(h);
  }
}

XH_Status XH_UART_BSP_UsbCdcStEnable(void *usb_device)
{
  /* ST USB Device CDC 类由 CubeMX 生成（usbd_cdc_if.c），这里只确认句柄可用。
     收发都通过 CDC_Transmit_FS / CDC_Receive_FS 桥接，不做任何轮询。 */
  return (usb_device != nullptr) ? XH_STATUS_OK : XH_STATUS_PTR_NULL;
}

/* USB CDC 发送诊断计数：用于定位"数据写了但没上总线"的问题 */
uint32_t s_usb_tx_attempts;
uint32_t s_usb_tx_ok;
uint32_t s_usb_tx_busy;
uint32_t s_usb_tx_last_ret;

XH_Status XH_UART_BSP_UsbCdcStartTx(const uint8_t *data, uint16_t len)
{
  if ((data == nullptr) || (len == 0u)) {
    return XH_STATUS_ARG_ERR;
  }
  /* ST 的 USBD_CDC_TransmitPacket() 有个坑：它**先**把 TxState 置 1，再调用
     USBD_LL_Transmit，且**忽略后者的返回值**。若在 USB 还没枚举完成时发送，
     传输根本没被挂起，但 TxState 永远停在 1 —— 之后所有 CDC_Transmit_FS 都返回
     USBD_BUSY，USB 发送永久死掉（实测 EP1 的 IN 完成回调一次都没触发过）。
     因此这里必须先确认设备已处于 CONFIGURED 状态，否则直接丢弃。 */
  extern USBD_HandleTypeDef hUsbDeviceFS;
  if (hUsbDeviceFS.dev_state != USBD_STATE_CONFIGURED) {
    ++s_usb_tx_attempts;
    ++s_usb_tx_busy;
    s_usb_tx_last_ret = USBD_BUSY;
    return XH_STATUS_BUSY;
  }
  ++s_usb_tx_attempts;
  const uint8_t ret = CDC_Transmit_FS(const_cast<uint8_t *>(data), len);
  s_usb_tx_last_ret = ret;
  if (ret == USBD_OK) {
    ++s_usb_tx_ok;
    return XH_STATUS_OK;
  }
  ++s_usb_tx_busy;
  return XH_STATUS_BUSY;
}

void XH_UART_BSP_UsbCdcTxDiag(uint32_t *attempts, uint32_t *ok, uint32_t *busy,
                              uint32_t *last_ret)
{
  if (attempts != nullptr) { *attempts = s_usb_tx_attempts; }
  if (ok != nullptr) { *ok = s_usb_tx_ok; }
  if (busy != nullptr) { *busy = s_usb_tx_busy; }
  if (last_ret != nullptr) { *last_ret = s_usb_tx_last_ret; }
}

/* ------------------------------------------------------------------------- */
/* HAL 回调：只做「投递到环形缓冲 + 重新挂起」，不做任何等待                 */
/* ------------------------------------------------------------------------- */
extern "C" void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if (static_cast<void *>(huart) != s_rx_owner) {
    return;
  }
  XH_UART_v1_OnRxData(huart, &s_rx_byte, 1u);
  RearmRx();
}

extern "C" void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
  if (static_cast<void *>(huart) != s_rx_owner) {
    return;
  }
  if (Size != 0u) {
    XH_UART_v1_OnRxData(huart, s_dma_rx_buf, Size);
  }
  RearmRx();
}

extern "C" void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
  /* 通知模块层：这段常驻缓冲已经发完，可以推进发送环了 */
  XH_UART_v1_OnTxComplete(huart);
}

extern "C" void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (static_cast<void *>(huart) != s_rx_owner) {
    return;
  }
  /* 溢出/帧错误后 HAL 会退出接收，必须重新挂起，否则永久收不到数据 */
  RearmRx();
}
