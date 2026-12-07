# X-HiBer-UART

把片上 **USART/UART** 与 **USB CDC**（ST USB Device）统一成同一种「端口」对象：
同样的 `Read/Write/Flush` 视角，不必区分底层是 DMA 串口还是 USB 虚拟串口。

## 铁律：不做硬件轮询

RTOS 下轮询接收不可接受——任务随时被抢占，`while(!RXNE)` 或"每次 Poll 取一次"
都无法保证在字节间隔内取走数据。实测 115200 下连续 12 字节用轮询只能收到 1 字节，
其余被 ORE 覆盖丢弃。

因此本库：

- **接收在 `Register()` 时就挂好 IT/DMA 通道**，回调里只做「写环形缓冲 + 重新挂起」；
- **`XH_UART_v1_Poll()` 不做任何硬件收发**，只保留软件侧钩子；
- **`AUTO` 只在 DMA 与 IT 之间选，永不降级到轮询**；想用轮询必须显式声明
  `XH_UART_MODE_POLLING`，且只适用于裸机/极低速场景；
- 用户要 DMA 但 CubeMX 没生成 DMA 配置时**直接报错，不静默替换**；
- Init 后用 `XH_UART_v1_GetModes()` 可读回实际生效的方式，便于上板确认。

**选择权在用户**：用中断还是 DMA 由 CubeMX 生成的 HAL 初始化代码决定
（DMA 通道、NVIC、引脚都在那里配好），库只负责按声明去挂接对应的 HAL 接口。

## 快速开始

```cmake
set(XH_UART_LIB_TYPE "STATIC" CACHE STRING "" FORCE)   # STATIC | OBJECT
set(XH_HAL_VERSION "1" CACHE STRING "" FORCE)          # 1 现役 / 2 预留
add_subdirectory(submodules/X-HiBer-OS)
add_subdirectory(submodules/X-HiBer-UART)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE xhiber_uart)
```

```c
#include "xh_uart.h"

void App_Init(void)   /* 必须在 RTOS 启动前、CubeMX 外设初始化之后 */
{
  (void)XH_UART_v1_Init();

  /* 片上串口：AUTO = 有 DMA 走 DMA，否则走中断，绝不轮询 */
  XH_UART_PortCfg uart = {
      .kind = XH_UART_KIND_USART,
      .instance = &huart6,
      .baud = 115200u,
      .name = "log",
  };
  void *log_port = nullptr;
  (void)XH_UART_v1_Register(&uart, &log_port);

  /* USB CDC：句柄由 usbd_cdc_if.c 侧以 void* 形式提供 */
  XH_UART_PortCfg usb = {
      .kind = XH_UART_KIND_USB_CDC_ST,
      .instance = XH_UsbDeviceHandle(),
      .name = "usb",
  };
  void *usb_port = nullptr;
  (void)XH_UART_v1_Register(&usb, &usb_port);
}
```

```c
/* 线程里：发送不阻塞；接收从环形缓冲取 */
(void)XH_UART_v1_Write(log_port, "hello\r\n", 7u, 0u);

uint8_t buf[64];
const uint32_t n = XH_UART_v1_Read(log_port, buf, sizeof(buf), 0u);
```

## 中断/DMA 前提

| 项 | 要求 |
| --- | --- |
| USART 中断 | 工程里必须有对应的 `USARTx_IRQHandler` 调用 `HAL_UART_IRQHandler`。RM_C 里 CubeMX **没有生成 `USART6_IRQHandler`**，已由应用补齐，缺了会落默认死循环 |
| 中断优先级 | 必须高于 `configMAX_SYSCALL_INTERRUPT_PRIORITY`（本项目为 5，实测取 3），否则内核临界区会压住它导致溢出 |
| DMA 接收 | 由 CubeMX 生成 DMA 通道即可；库检测到 `hdmarx` 就挂 `HAL_UARTEx_ReceiveToIdle_DMA` |
| DMA 缓冲 | 必须在主 RAM（CCM 不可被 DMA 访问） |

## 状态

`0.1.0`。已验证：USART 接收（DMA+IDLE，回显 12/12 字节）、USART 发送（中断）、
USB CDC 发送（COM10 实测有输出）。USB CDC 接收方向、发送改 DMA、大包压测待补齐。

## 许可

LGPL-3.0，见 [LICENSE](LICENSE)。

## USB CDC 实测与限制

接收与发送都已实测（板A，COM10）：

| 场景 | 结果 |
| --- | --- |
| 短报文（单次 `XH_UART_v1_Write` ≤ 64 B） | 正常送达 |
| 1024 字节突发回显 | **514 / 1024 字节**（约 50%），内容完全正确 |

**机制**：`CDC_Transmit_FS()` 在上一包未发完时返回 `USBD_BUSY`，完成事件由 USB 中断
（`USBD_CDC_DataIn`，实测正常触发）推进。本库在 USB CDC 的写路径上做了**有界重试**
（`UartWrite` 内 4000 次 × 短忙等），把突发回显从最初的 256/1024 提升到 514/1024。
重试有上限，不会长期阻塞线程。

**接收环**：USB CDC 默认 2048 B（`kUsbRxSize`），USART 默认 512 B。

**注意**：板A 的周期日志走的是 USART6（`g_uart_log`），并不经 USB CDC；
COM10 上只能看到显式写到 USB 端口的内容（如 `[U] usb_cdc ok` 探针与回显）。

**若要进一步提高 USB CDC 突发吞吐**：需要提高 USB 栈 IN 完成的处理频率
（或在模块层实现不依赖完成回调的发送环），这属于 USB 栈层面的工作。