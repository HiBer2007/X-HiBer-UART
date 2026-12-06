/**
 * @file    xh_uart_c.h
 * @brief   X-HiBer-UART 的 C ABI 接口。
 *
 * 把 USART/UART 与 USB CDC（ST USBD / USBX / XRUSB）统一成"端口"对象：
 *   - 同样的 Read/Write/Poll 视角，不必区分底层是 DMA 串口还是 USB 虚拟串口；
 *   - 注册时确认波特率等参数；
 *   - 收发缓冲可放入 CCM（DMA 缓冲除外，必须在主 RAM）。
 */
#ifndef XH_UART_C_H
#define XH_UART_C_H

#include "xh_def.h"
#include "xh_os.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 端口种类。 */
typedef enum XH_UART_Kind : int32_t {
  XH_UART_KIND_USART = 0,            /**< 片上 USART/UART（DMA + IDLE 接收） */
  XH_UART_KIND_USB_CDC_ST = 1,       /**< STM32 USB Device 库的 CDC 类 */
  XH_UART_KIND_USB_CDC_USBX = 2,     /**< ThreadX USBX（预留） */
  XH_UART_KIND_USB_CDC_XRUSB = 3     /**< LibXR XRUSB（预留） */
} XH_UART_Kind;

/** @brief 端口配置。 */
typedef struct XH_UART_PortCfg {
  XH_UART_Kind kind;        /**< 底层种类 */
  void *instance;           /**< USART: UART_HandleTypeDef*；USB: 设备句柄指针 */
  uint32_t baud;            /**< USART 实配波特率；USB CDC 为虚拟值（仅记录） */
  uint16_t rx_size;         /**< 接收环形缓冲字节数（0 = 默认 512） */
  uint16_t tx_size;         /**< 发送缓冲字节数（0 = 默认 512） */
  bool use_ccm;             /**< 缓冲与元数据放入 CCM（DMA 缓冲自动留在主 RAM） */
  const char *name;         /**< 调试名 */
  XH_OS_ThreadCfg thread;   /**< 可选泵线程；name 为 nullptr 表示不创建 */
} XH_UART_PortCfg;

typedef struct XH_UART_Stats {
  uint32_t rx_bytes;
  uint32_t tx_bytes;
  uint32_t rx_dropped;
  uint32_t tx_dropped;
  uint32_t overrun_errors;
  uint32_t framing_errors;
} XH_UART_Stats;

XH_Status XH_UART_Init(void);
XH_Status XH_UART_Start(void);

/** @brief 注册一个端口（在 RTOS 启动前完成）。 */
XH_Status XH_UART_Register(const XH_UART_PortCfg *cfg, void **out);

/** @brief 按名字查找端口。 */
void *XH_UART_PortFind(const char *name);

/** @brief 读：返回实际读到的字节数；超时返回 0。 */
uint32_t XH_UART_Read(void *port, void *data, uint32_t len, uint32_t timeout_ms);

/** @brief 写：返回实际写入的字节数。 */
uint32_t XH_UART_Write(void *port, const void *data, uint32_t len, uint32_t timeout_ms);

/** @brief 等待发送完成。 */
XH_Status XH_UART_Flush(void *port, uint32_t timeout_ms);

/** @brief 无 RTOS 时的泵。 */
void XH_UART_Poll(void);

XH_Status XH_UART_GetStats(void *port, XH_UART_Stats *out);

const char *XH_UART_Version(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* XH_UART_C_H */