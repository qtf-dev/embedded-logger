/**
 * @file    log.h
 * @brief   嵌入式多通道日志与波形遥测引擎对外统一入口 (ISO C99)
 *
 * @details
 * 核心能力：
 * - 多端口（Port）与多通道（Channel）解耦，支持严格优先级与防饥饿配额调度；
 * - 编译期最大等级 + 运行期全局主控 + 静态按 Tag 动态分级过滤；
 * - 正交支持异步非阻塞（ISR 安全）、异步阻塞（防丢）与同步直出（启动/故障现场）；
 * - 内置十六进制内存转储（HexDump）与 VOFA+ JustFloat 二进制波形输出（建议绑定专用 Port）；
 * - 零动态内存分配，支持时间源与调度让出钩子依赖注入，完全独立于具体 MCU 与 OS。
 */

#ifndef LOG_H
#define LOG_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdarg.h>
#include "log_cfg.h"
#include "log_fmt.h"
#include "log_port.h"
#include "log_channel.h"

/* ========================================================================= *
 * 外部平台钩子函数指针类型（依赖注入）
 * ========================================================================= */

/** @brief 获取系统单调时间戳（单位：毫秒，用于日志时间戳与阻塞超时计算） */
typedef uint32_t (*log_timestamp_fn)(void);

/** @brief 阻塞等待期间的可选让出回调（例如 RTOS 下调用任务延时/让出 CPU） */
typedef void (*log_yield_fn)(void);

/* ========================================================================= *
 * 引擎初始化、钩子注入与通道注册管理
 * ========================================================================= */

/**
 * @brief 初始化日志引擎全局状态（复位通道表、Tag 过滤表与默认等级）
 */
void log_engine_init(void);

/**
 * @brief 注入系统时间戳回调函数（传 NULL 表示不使用时间戳）
 */
void log_set_timestamp_cb(log_timestamp_fn fn);

/**
 * @brief 注入阻塞等待期间的可选让出回调（裸机可不注册，RTOS 可注入任务让出函数）
 */
void log_set_yield_cb(log_yield_fn fn);

/**
 * @brief 将已初始化的通道注册到全局调度表（参与 log_poll() 优先级仲裁）
 * @param ch  已通过 log_channel_init() 初始化的通道指针
 * @return LOG_OK 成功；表满返回 LOG_ERR_FULL；未初始化返回 LOG_ERR_NOT_INIT
 */
log_status_t log_register_channel(log_channel_t *ch);

/**
 * @brief 从全局调度表注销指定通道
 */
log_status_t log_unregister_channel(log_channel_t *ch);

/** @brief 设置默认文本日志通道（供 LOG_E / LOG_W / LOG_I / LOG_D / LOG_V / LOG_HEX 使用） */
void log_set_default_channel(log_channel_t *ch);

/** @brief 获取当前默认文本日志通道 */
log_channel_t *log_get_default_channel(void);

/** @brief 设置默认波形输出通道（供 LOG_PLOT 使用，建议绑定专用物理 Port） */
void log_set_default_plot_channel(log_channel_t *ch);

/** @brief 获取当前默认波形输出通道 */
log_channel_t *log_get_default_plot_channel(void);

/* ========================================================================= *
 * 运行期日志等级控制（全局主控 + 按 Tag 独立分级）
 * ========================================================================= */

/**
 * @brief 设置运行期全局主控上限等级（高于此等级的所有日志直接被快速过滤）
 */
void log_set_master_level(log_level_t level);

/**
 * @brief 获取当前运行期全局主控上限等级
 */
log_level_t log_get_master_level(void);

/**
 * @brief 设置未单独配置 Tag 时的默认运行期等级
 */
void log_set_default_level(log_level_t level);

/**
 * @brief 按模块 Tag 动态设置运行期日志等级（传 "*" 等效于设置默认等级）
 * @param tag    模块标签字符串（如 "LCR_DSP"、"USB"）
 * @param level  该模块允许输出的最高详细等级
 * @return LOG_OK 成功；Tag 表满返回 LOG_ERR_FULL；参数非法返回 LOG_ERR_PARAM
 */
log_status_t log_set_tag_level(const char *tag, log_level_t level);

/**
 * @brief 查询指定 Tag 当前生效的运行期日志等级
 */
log_level_t log_get_tag_level(const char *tag);

/**
 * @brief 判断指定 Tag 与等级在当前运行期配置下是否允许输出
 */
bool log_should_output(log_level_t level, const char *tag);

/* ========================================================================= *
 * 核心日志、原始格式化、HexDump 与 VOFA+ 波形输出接口
 * ========================================================================= */

/**
 * @brief 标准格式化日志输出（自动拼装颜色、等级、时间戳、Tag、文件行号与换行）
 * @param ch          目标通道
 * @param level       日志等级
 * @param tag         模块标签（可为 NULL）
 * @param file        源文件路径（可为 NULL，内部自动提取纯文件名）
 * @param line        代码行号
 * @param mode        写入模式（异步非阻塞 / 异步阻塞 / 同步直出）
 * @param timeout_ms  阻塞模式超时时间（毫秒）
 * @param fmt         格式字符串
 * @return LOG_OK 成功，或对应错误码
 */
log_status_t log_write(log_channel_t *ch, log_level_t level, const char *tag,
                       const char *file, int line, log_write_mode_t mode,
                       uint32_t timeout_ms, const char *fmt, ...);

/**
 * @brief 中断（ISR）安全格式化日志输出（强制异步非阻塞，采用更小的栈上局部缓冲）
 */
log_status_t log_write_isr(log_channel_t *ch, log_level_t level, const char *tag,
                           const char *fmt, ...);

/**
 * @brief 无头部装饰的原始格式化输出（行为类似 printf）
 */
log_status_t log_printf(log_channel_t *ch, log_write_mode_t mode,
                        uint32_t timeout_ms, const char *fmt, ...);

/**
 * @brief 十六进制内存转储输出（每行 16 字节，自动分段防大块溢出）
 */
log_status_t log_hexdump(log_channel_t *ch, const char *tag,
                         const uint8_t *data, size_t len,
                         log_write_mode_t mode, uint32_t timeout_ms);

/**
 * @brief VOFA+ JustFloat 协议二进制波形输出（IEEE 754 float 数组 + 包尾 00 00 80 7F）
 * @note  零浮点运算与零格式化开销，可直接用于高频中断（传入 LOG_WRITE_ASYNC_NONBLOCK）；
 *        JustFloat 为纯二进制流，请绑定专用物理 Port，勿与文本日志混用同一物理口。
 */
log_status_t log_plot_justfloat(log_channel_t *ch, const float *values, size_t count,
                                log_write_mode_t mode, uint32_t timeout_ms);

/* ========================================================================= *
 * 调度泵送、DMA 完成续传与强制冲刷接口
 * ========================================================================= */

/**
 * @brief 驱动单个物理端口按优先级发送一轮数据（内部保证 FRAMED 整帧原子性与防饥饿配额）
 * @param port  目标物理端口
 * @return 本次调度实际发出的字节数
 */
size_t log_poll_port(log_port_t *port);

/**
 * @brief 驱动所有已注册通道对应的物理端口按优先级发送一轮数据（在主循环或后台任务中周期调用）
 * @return 本轮所有端口合计发出的字节数
 */
size_t log_poll(void);

/**
 * @brief 异步 DMA 发送完成中断回调：清除端口忙标志并立即尝试续传下一段数据
 * @param port  完成本次发送的物理端口
 */
void log_port_tx_done_isr(log_port_t *port);

/**
 * @brief 阻塞冲刷指定通道内全部已入队数据，直至缓冲区为空或超时
 * @param ch          目标通道
 * @param timeout_ms  超时时间（毫秒；0 表示使用默认自旋上限）
 * @return LOG_OK 全部发完；超时返回 LOG_ERR_TIMEOUT
 */
log_status_t log_flush(log_channel_t *ch, uint32_t timeout_ms);

/* ========================================================================= *
 * 便捷日志与波形宏（严格兼容 ISO C99，无 GNU ##__VA_ARGS__ 扩展警告）
 * ========================================================================= */

/* 文件级局部编译期等级覆盖：用户可在 #include "log.h" 前定义 LOG_LOCAL_LEVEL */
#ifdef LOG_LOCAL_LEVEL
    #define LOG_EFFECTIVE_COMPILE_LEVEL LOG_LOCAL_LEVEL
#else
    #define LOG_EFFECTIVE_COMPILE_LEVEL LOG_CFG_COMPILE_LEVEL
#endif

#if LOG_CFG_ENABLE_FILE_LINE
    #define LOG_FILE_ARG    __FILE__
    #define LOG_LINE_ARG    __LINE__
#else
    #define LOG_FILE_ARG    ((const char *)NULL)
    #define LOG_LINE_ARG    0
#endif

/* 常规异步非阻塞日志宏（默认通道） */
#if (LOG_EFFECTIVE_COMPILE_LEVEL >= LOG_LEVEL_ERROR)
    #define LOG_E(tag, ...) \
        ((void)log_write(log_get_default_channel(), LOG_LEVEL_ERROR, (tag), \
                         LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_ASYNC_NONBLOCK, 0U, __VA_ARGS__))
#else
    #define LOG_E(tag, ...) do { (void)(tag); } while (0)
#endif

#if (LOG_EFFECTIVE_COMPILE_LEVEL >= LOG_LEVEL_WARN)
    #define LOG_W(tag, ...) \
        ((void)log_write(log_get_default_channel(), LOG_LEVEL_WARN, (tag), \
                         LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_ASYNC_NONBLOCK, 0U, __VA_ARGS__))
#else
    #define LOG_W(tag, ...) do { (void)(tag); } while (0)
#endif

#if (LOG_EFFECTIVE_COMPILE_LEVEL >= LOG_LEVEL_INFO)
    #define LOG_I(tag, ...) \
        ((void)log_write(log_get_default_channel(), LOG_LEVEL_INFO, (tag), \
                         LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_ASYNC_NONBLOCK, 0U, __VA_ARGS__))
#else
    #define LOG_I(tag, ...) do { (void)(tag); } while (0)
#endif

#if (LOG_EFFECTIVE_COMPILE_LEVEL >= LOG_LEVEL_DEBUG)
    #define LOG_D(tag, ...) \
        ((void)log_write(log_get_default_channel(), LOG_LEVEL_DEBUG, (tag), \
                         LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_ASYNC_NONBLOCK, 0U, __VA_ARGS__))
#else
    #define LOG_D(tag, ...) do { (void)(tag); } while (0)
#endif

#if (LOG_EFFECTIVE_COMPILE_LEVEL >= LOG_LEVEL_VERBOSE)
    #define LOG_V(tag, ...) \
        ((void)log_write(log_get_default_channel(), LOG_LEVEL_VERBOSE, (tag), \
                         LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_ASYNC_NONBLOCK, 0U, __VA_ARGS__))
#else
    #define LOG_V(tag, ...) do { (void)(tag); } while (0)
#endif

/* 同步阻塞直出宏（适用于启动早期、断言失败、HardFault 遗言） */
#define LOG_SYNC_E(tag, ...) \
    ((void)log_write(log_get_default_channel(), LOG_LEVEL_ERROR, (tag), \
                     LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_SYNC_DIRECT, 0U, __VA_ARGS__))

/* 异步阻塞保底宏（缓冲满时等待腾出空间，适用于关键信息防丢，严禁在 ISR 调用） */
#define LOG_BLOCK_I(tag, timeout_ms, ...) \
    ((void)log_write(log_get_default_channel(), LOG_LEVEL_INFO, (tag), \
                     LOG_FILE_ARG, LOG_LINE_ARG, LOG_WRITE_ASYNC_BLOCKING, (timeout_ms), __VA_ARGS__))

/* 中断（ISR）安全日志宏（强制异步非阻塞 + 轻量栈缓冲） */
#define LOG_ISR_E(tag, ...) \
    ((void)log_write_isr(log_get_default_channel(), LOG_LEVEL_ERROR, (tag), __VA_ARGS__))
#define LOG_ISR_W(tag, ...) \
    ((void)log_write_isr(log_get_default_channel(), LOG_LEVEL_WARN, (tag), __VA_ARGS__))
#define LOG_ISR_I(tag, ...) \
    ((void)log_write_isr(log_get_default_channel(), LOG_LEVEL_INFO, (tag), __VA_ARGS__))

/* 内存 HexDump 与 VOFA+ JustFloat 波形便捷宏 */
#define LOG_HEX(tag, buf, len) \
    ((void)log_hexdump(log_get_default_channel(), (tag), (const uint8_t *)(buf), (len), \
                       LOG_WRITE_ASYNC_NONBLOCK, 0U))

#define LOG_PLOT(values, cnt) \
    ((void)log_plot_justfloat(log_get_default_plot_channel(), (values), (cnt), \
                              LOG_WRITE_ASYNC_NONBLOCK, 0U))

#ifdef __cplusplus
}
#endif

#endif /* LOG_H */
