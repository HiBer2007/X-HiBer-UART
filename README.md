# X-HiBer-UART

USART/USB CDC 统一串口库：把片上 USART/UART 与 USB CDC（ST USB Device）
抽象成同一种「端口」对象——同样的 `Read / Write / Flush` 视角，不必区分底层
是 DMA 串口还是 USB 虚拟串口；适合做统一日志口、命令行通道与协议串口。

- **声明-校验-回填的传输模式**：`AUTO / DMA / IT / POLLING` 由用户声明，
  库按 CubeMX 实际生成的 DMA 通道校验；`AUTO` 只在 DMA 与 IT 之间选，
  **永不降级到轮询**；声明 DMA 而工程没有 DMA 配置时明确报错，不静默替换；
  `GetModes()` 可读回实际生效方式；
- **接收在注册时一次挂好**：IT 单字节或 DMA+IDLE，回调只做「写环形缓冲 +
  重新挂起」，溢出/帧错误后自动重新挂起接收；
- **发送走常驻缓冲环**：`Write()` 把数据拷入内部发送环再启动 DMA/IT，
  返回后调用方缓冲可立即复用；`Poll()` 只做软件侧重试，**不做任何硬件轮询收发**；
- **端口按名注册/查找**：最多 8 个端口，`name` 用于 `PortFind` 反查；
- 全库无动态分配，无虚函数、无异常、无 RTTI。

## 依赖与集成

依赖：X-HiBer-OS（必须，先于本库 `add_subdirectory`）。

```bash
git submodule add https://github.com/HiBer2007/X-HiBer-UART.git submodules/X-HiBer-UART
```

```cmake
add_subdirectory(submodules/X-HiBer-OS)
add_subdirectory(submodules/X-HiBer-UART)
target_link_libraries(app PRIVATE xhiber_uart)   # 别名 XH::uart
```

宿主工程若提供 `stm32cubemx` 接口目标，本库自动 PRIVATE 继承其头文件路径
与编译宏。

### CMake 缓存变量

| 变量 | 类型 | 默认 | 说明 |
| --- | --- | --- | --- |
| `XH_UART_LIB_TYPE` | STRING | `STATIC` | 库类型：`STATIC` 或 `OBJECT` |
| `XH_HAL_VERSION` | STRING | `1` | HAL 后端版本：`1` = STM32Cube HAL（现役）；`2` = 预留 |
| `XH_UART_USE_CCM` | BOOL | `OFF` | 预留：当前版本尚未接入 CCM，缓冲一律使用内部静态区 |

非法取值会使 CMake 直接 `FATAL_ERROR`。编译标准 C23 / C++17。

### 硬件前提（CubeMX 侧）

- USART：引脚与波特率在 CubeMX 配置；走 DMA 需已生成对应 DMA 通道
  （`hdmarx` / `hdmatx`），走 IT 需已使能 NVIC 中断；
- 工程必须存在 `USARTx_IRQHandler` 调用 `HAL_UART_IRQHandler`（CubeMX 使能
  NVIC 中断即生成）；
- USB CDC：由 CubeMX 生成 USB Device CDC 类；`usbd_cdc_if.c` 的 USER CODE
  区需插桩两处（见下文「USB CDC 集成」）。

## 快速上手

C++ 权威接口（`xh_uart.hpp`，`XH::UART::Core` / `XH::UART::Port`）：

```cpp
#include "xh_uart.hpp"

static XH::UART::Port s_log;

void App_Init(void)   /* RTOS 启动前、CubeMX 外设初始化之后 */
{
  (void)XH::UART::Core::Init();

  XH_UART_PortCfg cfg = {
      .kind     = XH_UART_KIND_USART,
      .instance = &huart6,
      .baud     = 115200,             /* 与 CubeMX 实配一致 */
      .rx_size  = 1024,               /* 0 = 默认 512 */
      .name     = "log",
      .rx_mode  = XH_UART_MODE_AUTO,  /* 有 DMA 走 DMA，否则 IT */
      .tx_mode  = XH_UART_MODE_AUTO,
  };
  (void)XH::UART::Port::Register(&cfg, &s_log);

  (void)XH::UART::Core::Start();
}

void App_Log(const char *text, uint32_t len)
{
  (void)s_log.Write(text, len);       /* 非阻塞，写入常驻发送环 */
  (void)s_log.Flush(100);             /* 可选：等发送环排空 */
}

void App_PumpTask(void)               /* 周期调用 */
{
  XH::UART::Core::Poll();             /* 重试被 HAL 忙拒的发送 */
}
```

C 兼容层（`xh_uart.h`，`XH_UART_v1_*` 为上述类的浅封装）：

```c
#include "xh_uart.h"

static void *s_log;

void App_Init(void)
{
  (void)XH_UART_v1_Init();

  XH_UART_PortCfg cfg = {
      .kind     = XH_UART_KIND_USART,
      .instance = &huart6,
      .baud     = 115200,
      .name     = "log",
  };
  (void)XH_UART_v1_Register(&cfg, &s_log);

  XH_UART_TransferMode rx = XH_UART_MODE_AUTO, tx = XH_UART_MODE_AUTO;
  (void)XH_UART_v1_GetModes(s_log, &rx, &tx);   /* 回填实际生效方式 */

  (void)XH_UART_v1_Start();
}

void App_Run(void)
{
  (void)XH_UART_v1_Write(s_log, "hello\r\n", 7u, 0u);

  uint8_t buf[64];
  uint32_t n = XH_UART_v1_Read(s_log, buf, sizeof(buf), 0u);   /* 非阻塞读环 */

  XH_UART_v1_Poll();
}
```

### USB CDC 集成

注册时 `kind = XH_UART_KIND_USB_CDC_ST`，`instance` 传 USB 设备句柄
（CubeMX 全局 `&hUsbDeviceFS`）。另需在 `usbd_cdc_if.c` 的 USER CODE 区插桩：

```c
/* CDC_Receive_FS 内：收到主机数据 */
XH_UART_v1_UsbCdcOnReceive(Buf, *Len);

/* CDC_TransmitCplt_FS 内：IN 传输完成 */
extern void XH_UART_v1_UsbCdcOnTxComplete(void);
XH_UART_v1_UsbCdcOnTxComplete();
```

USB CDC 端口默认接收环 2048 字节（主机突发包远大于串口）；`baud` 为虚拟值，
仅作记录。

## 配置参考

### `XH_UART_PortCfg`（端口配置）

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `kind` | `XH_UART_Kind` | `USART`（片上串口）/ `USB_CDC_ST`（ST USB Device CDC）现役；`USB_CDC_USBX`、`USB_CDC_XRUSB` 预留，注册返回 `XH_STATUS_NOT_SUPPORT` |
| `instance` | `void *` | USART：`UART_HandleTypeDef*`；USB CDC：应用侧提供的设备句柄（如 `&hUsbDeviceFS`） |
| `baud` | `uint32_t` | USART 实配波特率；非 0 时注册会按该值重新初始化 UART，应与 CubeMX 保持一致；USB CDC 为虚拟值仅记录 |
| `rx_size` | `uint16_t` | 接收环形缓冲字节数；0 = 默认（USART 512、USB CDC 2048）；实际容量向上取整到 2 的幂，总量受内部 8192 字节接收区约束 |
| `tx_size` | `uint16_t` | 预留字段：当前版本发送环固定 512 字节（总量 4096 字节） |
| `use_ccm` | `bool` | 预留字段：当前版本缓冲一律使用内部静态区 |
| `name` | `const char *` | 调试名，用于 `PortFind`；最长 23 字符；空时默认 `"uart"` |
| `thread` | `XH_OS_ThreadCfg` | 预留字段：当前版本不创建内部泵线程，须调用方周期调用 `Poll()`（字段定义见 X-HiBer-OS `xh_os.h`） |
| `rx_mode` | `XH_UART_TransferMode` | 接收方式，默认 `AUTO`；见下「模式声明语义」 |
| `tx_mode` | `XH_UART_TransferMode` | 发送方式，默认 `AUTO`；见下「模式声明语义」 |

### `XH_UART_Stats`（统计，按端口）

| 字段 | 说明 |
| --- | --- |
| `rx_bytes` | 已写入接收环的字节数 |
| `tx_bytes` | 已接受的发送字节数 |
| `rx_dropped` | 接收环满丢弃的字节数 |
| `tx_dropped` | 发送环满（USART）或未枚举/重试耗尽（USB CDC）丢弃的字节数 |
| `overrun_errors` | 预留：当前版本不更新，恒为 0 |
| `framing_errors` | 预留：当前版本不更新，恒为 0 |

## 行为与约束

### 模式声明语义（声明-校验-回填）

| 声明 | 解析结果 |
| --- | --- |
| `XH_UART_MODE_AUTO` | 有 `hdmarx`/`hdmatx` → DMA；否则 → IT。**永不降级到轮询** |
| `XH_UART_MODE_DMA` | 要求 CubeMX 已生成对应 DMA 通道；缺失时注册返回 `XH_STATUS_NOT_SUPPORT`，明确报错不静默替换 |
| `XH_UART_MODE_IT` | 要求 NVIC 中断已使能 |
| `XH_UART_MODE_POLLING` | HAL1 后端接收与发送均直接拒绝（`XH_STATUS_NOT_SUPPORT`）：轮询接收在 RTOS 下必然丢数据，轮询发送阻塞调用线程 |

注册成功后用 `GetModes()`（C++：`Port::Modes()`）读回实际生效的
`rx_mode` / `tx_mode`。DMA 接收使用内部 256 字节主 RAM 缓冲 +
`HAL_UARTEx_ReceiveToIdle_DMA`；IT 接收单字节 + `HAL_UART_Receive_IT`。

### ISR 上下文规则

- 接收回调（`HAL_UART_RxCpltCallback` / `HAL_UARTEx_RxEventCallback`）只做
  「写环形缓冲 + 重新挂起」，不做任何等待；数据入口为 `XH_UART_v1_OnRxData()`。
- `HAL_UART_ErrorCallback` 路径中，溢出/帧错误后 BSP 自动重新挂起接收，
  防止接收通道永久停摆。
- 发送完成回调（`HAL_UART_TxCpltCallback` → `XH_UART_v1_OnTxComplete()`）
  推进常驻发送环，续发下一段。
- `Read()` / `Write()` / `Poll()` 属于线程上下文接口；接收环形缓冲为 SPSC 无锁
  环，ISR 写、线程读，无需加锁。
- USB CDC 收发由 `usbd_cdc_if.c` 插桩点驱动（`UsbCdcOnReceive` /
  `UsbCdcOnTxComplete`），同样只做写环/推进，不做等待。

### 读写语义

- `Read(data, len, timeout_ms)`：非阻塞读接收环，返回实际字节数；
  当前版本 `timeout_ms` 不阻塞（保留参数兼容后续版本），无数据返回 0。
- `Write(data, len, timeout_ms)`：USART 端口把数据拷入常驻发送环（512 字节）
  并启动一次连续段 DMA/IT 传输，环满即丢并计 `tx_dropped`，返回实际接受
  字节数；返回后调用方缓冲可立即复用。USB CDC 端口要求设备已 `CONFIGURED`
  （未枚举完成时直接丢弃），按 ≤ 64 字节单包步进发送，每包忙时最多重试 5 次
  （每次等 1 ms）；返回实际发出字节数。
- `Flush(timeout_ms)`：轮询推进发送环直到排空；`timeout_ms` 支持
  `XH_OS_WAIT_FOREVER`，超时返回 `XH_STATUS_TIMEOUT`。
- `Poll()`：对 HAL 忙时未发出的发送环数据做重试；**不做任何硬件轮询收发**。
  有 RTOS 时由周期线程调用，无 RTOS 时在主循环调用。

### 容量上限（编译期常量）

| 项 | 值 |
| --- | --- |
| 端口数 | 8 |
| 内部接收缓冲区总量 | 8192 字节（各端口按 2 的幂瓜分） |
| 内部发送环总量 | 4096 字节（每端口固定 512） |
| USART 默认接收环 | 512 字节 |
| USB CDC 默认接收环 | 2048 字节 |
| DMA 接收落点缓冲 | 256 字节（主 RAM，DMA 可达） |
| 端口名 | 23 字符 |

### DMA 与内存放置

DMA 只能访问主 RAM（CCM 不可达）。当前版本所有缓冲（含 DMA 落点）都在
内部静态区、位于主 RAM，无需用户干预；`use_ccm` 字段保留给后续 CCM 加速，
当前版本不生效。

## 文档

| 文档 | 内容 |
| --- | --- |
| [docs/quickstart.md](docs/quickstart.md) | 引入 → 注册端口 → 跑通收发，精简流程 |

## 性能与资源开销

链接期占用取自真实固件 Release 映像的逐库统计（`-Os`）：FLASH 2024 B / SRAM 13578 B，SRAM 主体为端口发送环 arena，容量由库宏配置。

## 版本

`0.1.0`（`XH_UART_v1_Version()`）。

## 许可

本项目采用 **OH IT'S HiBer'S SHIT 私有许可证（OIHS）版本 1.1**。OIHS 是私有、源码可用的许可证，不是开源许可证，不向公众授予使用许可。

除 OIHS 1.1 明确允许的情形外，任何使用均须取得单独的书面 OIHS-UAL；商业使用须取得明确允许商业使用的 UAL。官方发布的二进制发行文件可无需 UAL 用于非商业用途。贡献受 OIHS-CLA 管辖（参见 https://github.com/HiBer2007/OIHS）。

- 英文正式文本：[LICENSE](LICENSE)
- 中文译本：[LICENSE.CN](LICENSE.CN)

SPDX-License-Identifier: LicenseRef-OIHS-1.1
