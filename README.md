# X-HiBer-UART

把 USART/UART 与 USB CDC（ST USB Device / USBX / XRUSB）统一成同一个"端口"对象，读写视角一致。

## 特性

- **统一视角**：USART、USB CDC 都是端口，同一套 Read/Write/Flush
- **DMA + IDLE 接收**：片上 USART 用循环 DMA 收、IDLE 中断切帧，不丢字节
- **发送排队**：DMA 发送队列，写完即返回
- **三种 USB 后端**：ST USB Device（现役）、USBX / XRUSB（预留接口）
- **CCM 支持**：端口对象与收发环可入 CCM；DMA 缓冲自动留在主 RAM
- 依赖 `X-HiBer-Base`；可选 `X-HiBer-CCM`

## 快速开始

```cmake
add_subdirectory(submodules/X-HiBer-Base)
add_subdirectory(submodules/X-HiBer-UART)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE xhiber_uart)
```

## 文档

| 文档 | 内容 |
| --- | --- |
| [docs/quickstart.md](docs/quickstart.md) | 端口注册、读写、USB CDC 插桩点 |

## 状态

`0.1.0`：接口已定稿（M0 骨架），实现在 M4 里程碑落地并通过双板联调。

## 许可

LGPL-3.0，见 [LICENSE](LICENSE)。