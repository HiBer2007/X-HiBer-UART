# X-HiBer-UART 快速开始

## 1. 引入

```bash
git submodule add https://github.com/HiBer2007/X-HiBer-UART.git submodules/X-HiBer-UART
```

```cmake
add_subdirectory(submodules/X-HiBer-OS)
add_subdirectory(submodules/X-HiBer-UART)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE xhiber_uart)
```

可选缓存变量：`XH_UART_LIB_TYPE`（`STATIC`/`OBJECT`）、`XH_HAL_VERSION`
（`1`/`2`）、`XH_UART_USE_CCM`（预留，当前不生效）。

## 2. CubeMX 前提

- 走 DMA：为 USART 生成 RX/TX DMA 通道；
- 走中断：使能对应 USART 的 NVIC 中断（工程里要有
  `USARTx_IRQHandler` → `HAL_UART_IRQHandler`）；
- USB CDC：生成 USB Device CDC 类。

库按「声明-校验-回填」工作：`AUTO` 有 DMA 走 DMA、否则走 IT，永不降级到
轮询；声明 DMA 而工程没有 DMA 配置会注册报错，不会静默替换。

## 3. 初始化时序

1. **Init**：`main()` 里、CubeMX 外设初始化之后、RTOS 启动之前。
2. **Register**：紧随其后注册全部端口（最多 8 个）。
3. **Start**：RTOS 启动阶段调用；无 RTOS 时省略，主循环改调 `Poll()`。

接收通道在 Register 时一次挂好（IT 或 DMA），之后全部由中断驱动。

## 4. 最小示例

```c
#include "xh_uart.h"

static void *s_dbg;

void App_Init(void)
{
  (void)XH_UART_v1_Init();

  XH_UART_PortCfg cfg = {
      .kind     = XH_UART_KIND_USART,
      .instance = &huart6,
      .baud     = 115200,             /* 与 CubeMX 实配一致 */
      .rx_size  = 1024,                /* 0 = 默认 512 */
      .name     = "dbg",
      .rx_mode  = XH_UART_MODE_AUTO,   /* 有 DMA 走 DMA，否则 IT */
      .tx_mode  = XH_UART_MODE_AUTO,
  };
  (void)XH_UART_v1_Register(&cfg, &s_dbg);

  /* 回填实际生效方式，确认 DMA 真的挂上了 */
  XH_UART_TransferMode rx = XH_UART_MODE_AUTO, tx = XH_UART_MODE_AUTO;
  (void)XH_UART_v1_GetModes(s_dbg, &rx, &tx);
}

void App_Start(void)
{
  (void)XH_UART_v1_Start();
}

void App_Log(const char *text, uint32_t len)
{
  (void)XH_UART_v1_Write(s_dbg, text, len, 0u);   /* 非阻塞，写常驻发送环 */
}

void App_Pump(void)                    /* 周期调用 */
{
  XH_UART_v1_Poll();                   /* 重试被 HAL 忙拒的发送 */
}
```

USB CDC 端口：`kind = XH_UART_KIND_USB_CDC_ST`、`instance = &hUsbDeviceFS`，
并在 `usbd_cdc_if.c` 的 USER CODE 区插桩：

```c
/* CDC_Receive_FS 内 */
XH_UART_v1_UsbCdcOnReceive(Buf, *Len);

/* CDC_TransmitCplt_FS 内 */
extern void XH_UART_v1_UsbCdcOnTxComplete(void);
XH_UART_v1_UsbCdcOnTxComplete();
```

## 5. 无 RTOS 用法

```c
XH_OS_Config os_cfg = { .tick_fn = HAL_GetTick };
(void)XH_OS_v1_Init(&os_cfg);

(void)XH_UART_v1_Init();
(void)XH_UART_v1_Register(&cfg, &s_dbg);
/* 不调用 Start() */

for (;;) {
  XH_UART_v1_Poll();    /* 发送重试泵，时序由主循环决定 */
}
```

接收仍由中断驱动，主循环只负责发送泵；`Flush()` 在无 RTOS 时依赖
`tick_fn` 计时。

## 6. 常见问题

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| `Register` 返回 `XH_STATUS_NOT_SUPPORT` | 声明 `DMA` 但 CubeMX 没生成 DMA 通道；或声明 `POLLING`（后端拒绝轮询） | 补 DMA 配置或改 `AUTO`/`IT`；不要声明 `POLLING` |
| 接收恒为空 | 工程缺 `USARTx_IRQHandler`（中断落进默认死循环） | CubeMX 使能 NVIC 中断 |
| `Write` 返回小于请求长度 | 发送环满（USART）或未枚举/忙（USB CDC） | 周期调 `Poll()`；提高发送频率前先 `Flush`；USB 等待枚举完成 |
| USB CDC 发送永久无输出 | 设备未到 `CONFIGURED` 状态就发送 | 等枚举完成再写；检查 `usbd_cdc_if.c` 插桩是否齐全 |
| 波特率不符 | `baud` 与 CubeMX 实配不一致 | 保持一致；`baud` 非 0 时注册会按它重配 UART |
| `GetModes` 回填 `IT` 而期望 `DMA` | 工程没有 `hdmarx`/`hdmatx` | CubeMX 补 DMA 通道后重配 |
