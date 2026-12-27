# Portable Embedded Logger & Telemetry (C99)

一个轻量级、高解耦、零动态内存分配的嵌入式多通道日志与波形遥测 C99 组件，适用于裸机微控制器（ARM Cortex-M / RISC-V / DSP）、RTOS（FreeRTOS / RT-Thread / Zephyr）及桌面平台（Linux / Windows / macOS）。

## 依赖说明

本组件强依赖底层环形缓冲区组件 **[embedded-ring-buffer](https://github.com/qtf-dev/embedded-ring-buffer) (`>= v1.0.0`)**。

- **裸机 / Keil / IAR 工程**：将 `embedded-ring-buffer` 的 `inc/`、`src/` 与本组件的 `inc/`、`src/` 一并加入工程编译即可（头文件内置版本与存在性编译期校验）。
- **CMake 工程**：`CMakeLists.txt` 会按顺序自动检测父工程 `ring_buffer` 目标、`-DRING_BUFFER_DIR` / 同级 `../RingBuffer`，或在独立构建时自动通过 `FetchContent` 拉取。

---

## 核心特性

- **`Port` 与 `Channel` 分层解耦**：
  - `log_port_t` 通过回调表抽象 UART、USB CDC、SPI、CAN、RTT/SWO 等物理发送口，支持异步非阻塞与同步阻塞发送。
  - `log_channel_t` 封装独立逻辑业务流（文本日志、波形采样、HexDump 等），支持 1:1 独占端口或 N:1 多通道共享同一物理端口。
- **双存储模式（按通道配置）**：
  - `LOG_CH_MODE_STREAM`：纯字节流零帧头，配合 `rb_read_claim / rb_read_commit` 零拷贝直发 DMA/USB。
  - `LOG_CH_MODE_FRAMED`：2 字节长度头整帧定界，保证多通道共享端口时帧完整不交错，满载覆盖策略按整帧淘汰最旧数据而不破坏二进制包边界。
- **优先级调度与防饥饿配额**：同一端口下多通道按优先级（`0` 最高）仲裁发送，保证在途帧完整发送完毕后切换，并支持 `burst_limit` 防止高频通道饿死低优先级通道。
- **多执行语义与 ISR 安全**：
  - 异步非阻塞（`LOG_WRITE_ASYNC_NONBLOCK`，默认，ISR 安全）；
  - 异步阻塞带超时（`LOG_WRITE_ASYNC_BLOCKING`，满载自动泵送并等待）；
  - 同步阻塞直出（`LOG_WRITE_SYNC_DIRECT`，适用于启动早期、断言失败与崩溃现场）。
- **双层日志过滤与时间戳注入**：支持 6 级日志等级（`NONE` ~ `VERBOSE`）、全局编译期裁剪 + 文件级 `LOG_LOCAL_LEVEL`、运行期主控等级与静态按 Tag 动态分级表，支持时间戳钩子、VT100 颜色与文件名/行号开关。
- **可重入格式化引擎与 VOFA+ JustFloat 波形**：内置栈上可重入 `log_vsnprintf`（支持整型、十六进制、指针、字符串与浮点，可宏切换标准库 `vsnprintf`），原生支持 `log_hexdump` 与 VOFA+ **JustFloat** 高速二进制波形输出（推荐绑定专用物理端口）。

---

## 目录结构

```text
Log/
├── inc/
│   ├── log.h                  # 对外统一入口头文件
│   ├── log_cfg.h              # 编译期配置宏与状态码定义
│   ├── log_fmt.h              # 轻量可重入格式化引擎接口
│   ├── log_port.h             # 物理发送端口抽象接口
│   └── log_channel.h          # 逻辑通道与双模式缓冲接口
├── src/
│   ├── log.c                  # 日志引擎、Tag 过滤与多通道优先级调度
│   ├── log_fmt.c              # 格式化引擎实现
│   ├── log_port.c             # 物理端口管理实现
│   ├── log_channel.c          # 通道写入、整帧覆盖与零拷贝泵送实现
│   └── log_internal.h         # 内部协作声明
├── tests/
│   └── test_log.c             # 独立 C99 单元测试套件
├── .github/
│   └── workflows/ci.yml       # GitHub Actions 多平台 CI 流水线
├── .clang-format              # Allman 代码风格配置
├── .gitattributes             # 统一 LF 换行符配置
├── .gitignore                 # Git 忽略规则
├── CHANGELOG.md               # 版本变更日志
├── CMakeLists.txt             # CMake 构建、依赖解析与 CTest 集成
├── LICENSE                    # MIT 开源协议
└── README.md                  # 项目说明文档
```

---

## 快速上手

### 1. 初始化端口与双通道（日志 + 波形）

```c
#include "log.h"

static log_port_t    s_uart_port;
static log_channel_t s_log_ch;
static log_channel_t s_plot_ch;
static uint8_t       s_log_buf[2048];
static uint8_t       s_plot_buf[4096];

static size_t uart_write_async(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    /* 触发硬件 FIFO 或 DMA 发送，返回实际接收的字节数；忙则返回 0 */
    return hal_uart_try_send(data, len);
}

void app_log_init(void)
{
    log_engine_init();
    log_set_timestamp_cb(system_time_get_ms);

    const log_port_ops_t ops =
    {
        .write_async    = uart_write_async,
        .write_blocking = hal_uart_send_blocking,
        .is_busy        = hal_uart_is_tx_busy,
        .ctx            = NULL
    };
    log_port_init(&s_uart_port, &ops);

    /* 文本日志通道：高优先级，FRAMED 整帧定界 */
    log_channel_cfg_t log_cfg =
    {
        .port        = &s_uart_port,
        .buf         = s_log_buf,
        .buf_size    = sizeof(s_log_buf),
        .mode        = LOG_CH_MODE_FRAMED,
        .ovf_policy  = LOG_CH_OVF_DROP_NEW,
        .priority    = 0U,
        .burst_limit = 0U,
        .lock_ops    = &g_irq_lock
    };
    log_channel_init(&s_log_ch, &log_cfg);
    log_register_channel(&s_log_ch);
    log_set_default_channel(&s_log_ch);

    /* 波形通道：推荐绑定独立物理端口（如 USB CDC），STREAM 模式零拷贝高速发送 JustFloat */
    log_channel_cfg_t plot_cfg =
    {
        .port        = &s_usb_port,
        .buf         = s_plot_buf,
        .buf_size    = sizeof(s_plot_buf),
        .mode        = LOG_CH_MODE_STREAM,
        .ovf_policy  = LOG_CH_OVF_DROP_NEW,
        .priority    = 1U,
        .burst_limit = 0U,
        .lock_ops    = &g_irq_lock
    };
    log_channel_init(&s_plot_ch, &plot_cfg);
    log_register_channel(&s_plot_ch);
    log_set_default_plot_channel(&s_plot_ch);
}
```

### 2. 日常打印、Tag 分级、波形输出与后台泵送

```c
/* 按模块 Tag 动态调整输出等级 */
log_set_tag_level("DSP", LOG_LEVEL_DEBUG);
log_set_tag_level("USB", LOG_LEVEL_WARN);

/* 异步非阻塞日志、同步故障遗言、中断安全日志 */
LOG_I("MAIN", "System ready, ver=%d.%d", 1, 0);
LOG_D("DSP", "Rs=%.3f Ohm, Xs=%.3f Ohm", 100.25, -12.50);
LOG_SYNC_E("FAULT", "HardFault PC=0x%08lX", (unsigned long)pc);
LOG_ISR_W("ADC", "Overrange ch=%u", 1U);

/* VOFA+ JustFloat 高速二进制波形输出（建议绑定专用物理 Port） */
float sample[3] = {1.23f, 4.56f, 7.89f};
LOG_PLOT(sample, 3U);

/* 在主循环或低优先级任务中驱动异步发送 */
log_poll();
```

---

## 构建与单元测试（CMake + CTest）

```bash
cmake -B build -DRING_BUFFER_DIR=../RingBuffer
cmake --build build
ctest --test-dir build --output-on-failure
```

---

## 编译期配置宏

可通过编译器 `-D` 选项或定义 `LOG_USER_CONFIG` 指定配置头文件覆盖默认值：

| 配置宏 | 默认值 | 说明 |
| :--- | :--- | :--- |
| `LOG_CFG_COMPILE_LEVEL` | `LOG_LEVEL_DEBUG` | 全局编译期上限等级（支持文件级 `LOG_LOCAL_LEVEL` 局部覆盖） |
| `LOG_CFG_DEFAULT_RUNTIME_LEVEL` | `LOG_LEVEL_INFO` | 未单独配置 Tag 时的默认运行期等级 |
| `LOG_CFG_MAX_CHANNELS` | `8U` | 最多可注册通道数 |
| `LOG_CFG_MAX_TAG_ENTRIES` | `16U` | 静态 Tag 分级过滤表容量 |
| `LOG_CFG_FMT_BUF_SIZE` | `256U` | 任务上下文栈上格式化缓冲大小 |
| `LOG_CFG_ISR_FMT_BUF_SIZE` | `128U` | 中断上下文栈上格式化缓冲大小 |
| `LOG_CFG_ENABLE_COLOR` | `1` | 是否启用 VT100 彩色输出 |
| `LOG_CFG_ENABLE_TIMESTAMP` | `1` | 是否启用时间戳前缀 |
| `LOG_CFG_ENABLE_FILE_LINE` | `1` | 是否在日志头输出文件名与行号 |
| `LOG_CFG_ENABLE_FLOAT` | `1` | 是否启用文本日志 `%f` 浮点格式化（关闭可节省无 FPU 平台 Flash，不影响 JustFloat） |
| `LOG_CFG_ENABLE_TAG_FILTER` | `1` | 是否启用运行期按 Tag 动态分级过滤 |
| `LOG_CFG_ENABLE_STATS` | `1` | 是否启用通道运行期统计 |
| `LOG_CFG_USE_STD_VSNPRINTF` | `0` | `0` 使用内置轻量可重入格式化器；`1` 使用标准库 `vsnprintf` |

---

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。
