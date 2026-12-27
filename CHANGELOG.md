# 更新日志 (Changelog)

本文件遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.0.0/) 与 [语义化版本 (SemVer)](https://semver.org/lang/zh-CN/) 规范。

## [1.0.0] - 2026-12-26

### 新增 (Added)
- 基于 `Port`（物理接口）与 `Channel`（逻辑通道）解耦的分层架构，支持 1:1 独占与 N:1 同口复用。
- 支持严格优先级调度、帧边界原子续传与可选防饥饿配额（`burst_limit`），以及异步 DMA TX 完成回调接续（`log_port_tx_done_isr`）。
- 支持 `LOG_CH_MODE_STREAM`（零拷贝线性块直发）与 `LOG_CH_MODE_FRAMED`（2 字节长度头整帧定界及整帧覆盖淘汰）双模式。
- 正交支持异步非阻塞（ISR 安全）、异步阻塞等待（带超时与自动端口泵送）及同步阻塞直出三种写入语义。
- 支持 6 级日志等级、全局编译期等级 + 文件级 `LOG_LOCAL_LEVEL` 覆盖、运行期全局主控与静态按 Tag 分级过滤表。
- 内置可重入轻量格式化引擎 `log_vsnprintf`（支持整型、十六进制、指针、字符串精度及 IEEE 754 浮点数），并支持宏切换标准库 `vsnprintf`。
- 内置十六进制内存转储（`log_hexdump`）及 VOFA+ JustFloat 高速二进制波形输出（`log_plot_justfloat`）。
- 配套完整独立 C99 单元测试套件、CMake/CTest 脚本（含 `embedded-ring-buffer` 依赖解析）与 GitHub Actions CI。
