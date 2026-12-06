# -----------------------------------------------------------------------------
# X-HiBer-UART —— USART/UART 与 USB CDC（ST USBD / USBX / XRUSB）的统一访问视角。
#
# 依赖：X-HiBer-Base（核心 + OS）
# 用法：
#   add_subdirectory(submodules/X-HiBer-Base)
#   add_subdirectory(submodules/X-HiBer-UART)
#   target_link_libraries(app PRIVATE xhiber_uart)
# -----------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.20)

project(X-HiBer-UART VERSION 0.1.0 LANGUAGES C CXX)

set(XH_UART_LIB_TYPE "STATIC" CACHE STRING "xhiber_uart library type: STATIC or OBJECT")
set_property(CACHE XH_UART_LIB_TYPE PROPERTY STRINGS STATIC OBJECT)

if(NOT XH_UART_LIB_TYPE MATCHES "^(STATIC|OBJECT)$")
    message(FATAL_ERROR "X-HiBer-UART: XH_UART_LIB_TYPE must be STATIC or OBJECT")
endif()
set(XH_HAL_VERSION "1" CACHE STRING "STM32 HAL version: 1 or 2")
set_property(CACHE XH_HAL_VERSION PROPERTY STRINGS 1 2)
set(XH_UART_USE_CCM "OFF" CACHE BOOL "Enable X-HiBer-CCM accelerated buffers")
add_library(xhiber_uart ${XH_UART_LIB_TYPE}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/module/xh_uart.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/bsp/hal${XH_HAL_VERSION}/xh_uart_bsp.cpp)

add_library(XH::uart ALIAS xhiber_uart)

target_include_directories(xhiber_uart PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_include_directories(xhiber_uart PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/bsp)
target_link_libraries(xhiber_uart PUBLIC xhiber_base xhiber_base_os)
# 若宿主工程提供 stm32cubemx 接口目标（STM32CubeMX 生成的工程），
# 自动继承其包含路径与编译宏（FreeRTOS / CMSIS / HAL 头文件）。
if(TARGET stm32cubemx)
    target_link_libraries(xhiber_uart PRIVATE stm32cubemx)
endif()

set_target_properties(xhiber_uart PROPERTIES
    C_STANDARD 23
    C_STANDARD_REQUIRED ON
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE OFF
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(xhiber_uart PRIVATE -Wall -Wextra)
endif()