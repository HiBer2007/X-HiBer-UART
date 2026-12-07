/**
 * @file    xh_uart.h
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

/** @brief 传输方式。选择权在用户：库只按声明去挂 HAL 的中断/DMA 通道。 */
typedef enum XH_UART_TransferMode : int32_t {
  XH_UART_MODE_AUTO = 0,  /**< 在 DMA 与 IT 之间自动选，**永不降级到轮询** */
  XH_UART_MODE_DMA = 1,   /**< 走 HAL 的 DMA 通道（需 CubeMX 已生成 DMA 配置） */
  XH_UART_MODE_IT = 2,    /**< 走 HAL 的中断通道（需 CubeMX 已使能 NVIC） */
  XH_UART_MODE_POLLING = 3 /**< 轮询：仅裸机/极低速可用，RTOS 下会丢数据，必须显式选择 */
} XH_UART_TransferMode;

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
  XH_UART_TransferMode rx_mode; /**< 接收方式，默认 AUTO（=DMA 优先，绝不轮询） */
  XH_UART_TransferMode tx_mode; /**< 发送方式，默认 AUTO（=DMA 优先，绝不轮询） */
} XH_UART_PortCfg;

typedef struct XH_UART_Stats {
  uint32_t rx_bytes;
  uint32_t tx_bytes;
  uint32_t rx_dropped;
  uint32_t tx_dropped;
  uint32_t overrun_errors;
  uint32_t framing_errors;
} XH_UART_Stats;

XH_Status XH_UART_v1_Init(void);
XH_Status XH_UART_v1_Start(void);

/** @brief 注册一个端口（在 RTOS 启动前完成）。 */
XH_Status XH_UART_v1_Register(const XH_UART_PortCfg *cfg, void **out);

/** @brief 按名字查找端口。 */
void *XH_UART_v1_PortFind(const char *name);

/** @brief 读：返回实际读到的字节数；超时返回 0。 */
uint32_t XH_UART_v1_Read(void *port, void *data, uint32_t len, uint32_t timeout_ms);

/** @brief 写：返回实际写入的字节数。 */
uint32_t XH_UART_v1_Write(void *port, const void *data, uint32_t len, uint32_t timeout_ms);

/** @brief 等待发送完成。 */
XH_Status XH_UART_v1_Flush(void *port, uint32_t timeout_ms);

/** @brief 无 RTOS 时的泵：只做软件侧处理，不含任何硬件轮询收发。 */
void XH_UART_v1_Poll(void);

/**
 * @brief 底层收字节回调入口（ISR 或 DMA 完成回调里调用）。
 *
 * 由 BSP 的 HAL 回调转进来：只做「写环形缓冲」，不做任何等待。
 * @param instance 与 PortCfg::instance 相同的句柄，用于定位端口
 */
void XH_UART_v1_OnRxData(void *instance, const uint8_t *data, uint32_t len);

/** @brief 发送完成回调入口（BSP 在 HAL_UART_TxCpltCallback 里调用）。 */
void XH_UART_v1_OnTxComplete(void *instance);

/** @brief USB CDC 发送完成入口（CDC_TransmitCplt_FS 里调用）。 */
void XH_UART_v1_UsbCdcOnTxComplete(void);

/**
 * @brief USB CDC 收到数据的入口（由 CDC_Receive_FS 调用）。
 *
 * 与 XH_UART_v1_OnRxData 等价，但按 kind 定位端口，调用方无需持有句柄。
 */
void XH_UART_v1_UsbCdcOnReceive(const uint8_t *data, uint32_t len);

/** @brief 查询实际生效的传输方式（Init 后回填，便于上板确认）。 */
XH_Status XH_UART_v1_GetModes(void *port, XH_UART_TransferMode *rx_mode,
                           XH_UART_TransferMode *tx_mode);

XH_Status XH_UART_v1_GetStats(void *port, XH_UART_Stats *out);

const char *XH_UART_v1_Version(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* XH_UART_C_H */