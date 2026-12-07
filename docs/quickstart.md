# 快速开始

> 本页描述目标用法；完整行为在 M4 里程碑实现并验证。

## 1. 引入

```bash
git submodule add https://github.com/HiBer2007/X-HiBer-UART.git submodules/X-HiBer-UART
```

```cmake
add_subdirectory(submodules/X-HiBer-OS)
add_subdirectory(submodules/X-HiBer-UART)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE xhiber_uart)
```

## 2. 初始化时序

所有 X-HiBer 库遵守同一规则：

1. **Init**：在 `main()` 里、外设初始化之后、`osKernelInitialize()` 之前完成。
   只做绑定与注册，不调用任何 RTOS API。
2. **Start**：在 RTOS 启动阶段（`MX_FREERTOS_Init` 的线程创建区）调用，
   按 Init 结构体里给定的优先级与栈创建内部线程。

无 RTOS 时不调用 Start，改在主循环里调用 `XH_UART_v1_Poll()`。

## 3. 最小示例

```c
#include "xh_uart.hpp"

static void *g_dbg = nullptr;

void App_Init(void)
{
  XH_UART_v1_Init();

  XH_UART_PortCfg cfg = {
      .kind = XH_UART_KIND_USART,
      .instance = &huart6,
      .baud = 115200,
      .rx_size = 1024,
      .tx_size = 1024,
      .use_ccm = true,
      .name = "dbg",
      .thread = {.name = "uart_tx", .stack_size = 768,
                 .priority = XH_OS_PRIO_ABOVE_NORMAL},
  };
  XH_UART_v1_Register(&cfg, &g_dbg);
}

void App_Start(void) { XH_UART_v1_Start(); }

void App_Log(const char *text)
{
  XH_UART_v1_Write(g_dbg, text, (uint32_t)strlen(text), 10);
}
```

## 4. 无 RTOS 用法

```c
XH_OS_Config os_cfg = { .tick_fn = HAL_GetTick };
XH_OS_Init(&os_cfg);

XH_UART_v1_Init(&cfg);          /* 不调用 Start() */

for (;;) {
  XH_UART_v1_Poll();            /* 时序由你的主循环决定 */
}
```

## 5. 常见问题

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| 接收丢字节 | DMA 缓冲被放到 CCM | DMA 只能访问主 RAM，检查 `use_ccm` 的缓冲划分 |
| `XH_UART_v1_Write` 返回 0 | 泵线程未启动且未调用 `XH_UART_v1_Poll` | 有 RTOS 时调用 `XH_UART_v1_Start()` |
| USB CDC 无数据 | `usbd_cdc_if.c` 未插桩 | 按 docs 在 USER CODE 区加 3 个回调 |
| 波特率不符 | `baud` 与 CubeMX 实配不一致 | 两者保持一致；USB CDC 的 `baud` 仅作记录 |