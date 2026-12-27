/**
 * @file    log_cfg.h
 * @brief   嵌入式日志与波形组件默认编译期配置宏 (ISO C99)
 *
 * @details
 * 可通过编译器 -D 参数覆盖以下任意配置宏，或通过定义 LOG_USER_CONFIG
 * 指定外部用户配置头文件（例如 -DLOG_USER_CONFIG=\"app_log_cfg.h\"）。
 */

#ifndef LOG_CFG_H
#define LOG_CFG_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ========================================================================= *
 * 组件语义化版本号
 * ========================================================================= */

#define LOG_VERSION_MAJOR               1U
#define LOG_VERSION_MINOR               0U
#define LOG_VERSION_PATCH               0U
#define LOG_VERSION_CODE                ((LOG_VERSION_MAJOR * 10000U) + (LOG_VERSION_MINOR * 100U) + LOG_VERSION_PATCH)

/* ========================================================================= *
 * 日志等级数值定义（数值越大越详细，与常见嵌入式日志分级惯例一致）
 * ========================================================================= */

#define LOG_LEVEL_NONE                  0U  /**< 关闭全部日志输出 */
#define LOG_LEVEL_ERROR                 1U  /**< 严重错误：影响核心功能的故障 */
#define LOG_LEVEL_WARN                  2U  /**< 警告：潜在异常或降级运行 */
#define LOG_LEVEL_INFO                  3U  /**< 信息：关键状态与业务流程节点 */
#define LOG_LEVEL_DEBUG                 4U  /**< 调试：开发阶段诊断信息 */
#define LOG_LEVEL_VERBOSE               5U  /**< 详尽：高频跟踪与细粒度数据 */

/* ========================================================================= *
 * 可选的外部用户配置覆盖
 * ========================================================================= */

#ifdef LOG_USER_CONFIG
#include LOG_USER_CONFIG
#endif

/** 全局编译期最大日志等级（高于此等级的 LOG_* 宏在预处理阶段被完全剔除，零开销） */
#ifndef LOG_CFG_COMPILE_LEVEL
#define LOG_CFG_COMPILE_LEVEL           LOG_LEVEL_DEBUG
#endif

/** 运行期默认日志等级（未单独配置 Tag 时采用此等级） */
#ifndef LOG_CFG_DEFAULT_RUNTIME_LEVEL
#define LOG_CFG_DEFAULT_RUNTIME_LEVEL   LOG_LEVEL_INFO
#endif

/** 引擎最多可注册的逻辑通道数量 */
#ifndef LOG_CFG_MAX_CHANNELS
#define LOG_CFG_MAX_CHANNELS            8U
#endif

/** 静态 Tag 等级过滤表容量（零动态内存分配） */
#ifndef LOG_CFG_MAX_TAG_ENTRIES
#define LOG_CFG_MAX_TAG_ENTRIES         16U
#endif

/** Tag 过滤表中单条 Tag 名称最大保存长度（含结尾 '\0'） */
#ifndef LOG_CFG_TAG_MAX_LEN
#define LOG_CFG_TAG_MAX_LEN             16U
#endif

/** 任务/主循环上下文栈上格式化暂存缓冲字节数 */
#ifndef LOG_CFG_FMT_BUF_SIZE
#define LOG_CFG_FMT_BUF_SIZE            256U
#endif

/** 中断（ISR）上下文栈上格式化暂存缓冲字节数 */
#ifndef LOG_CFG_ISR_FMT_BUF_SIZE
#define LOG_CFG_ISR_FMT_BUF_SIZE        128U
#endif

/** 是否启用 VT100 终端彩色输出（1：启用；0：关闭） */
#ifndef LOG_CFG_ENABLE_COLOR
#define LOG_CFG_ENABLE_COLOR            1
#endif

/** 是否启用时间戳前缀输出（需配合 log_set_timestamp_cb() 注入时钟源） */
#ifndef LOG_CFG_ENABLE_TIMESTAMP
#define LOG_CFG_ENABLE_TIMESTAMP        1
#endif

/** 是否在日志头中包含源文件名与行号（1：启用；0：关闭以节省 Flash 字符串常量） */
#ifndef LOG_CFG_ENABLE_FILE_LINE
#define LOG_CFG_ENABLE_FILE_LINE        1
#endif

/** 是否启用文本日志中的浮点数格式化支持（%f；关闭可显著节省无 FPU 平台 Flash，不影响 JustFloat） */
#ifndef LOG_CFG_ENABLE_FLOAT
#define LOG_CFG_ENABLE_FLOAT            1
#endif

/** 是否启用运行期按 Tag 动态分级过滤表（1：启用；0：裁剪） */
#ifndef LOG_CFG_ENABLE_TAG_FILTER
#define LOG_CFG_ENABLE_TAG_FILTER       1
#endif

/** 是否启用通道运行期统计计数（已发帧数、已发字节数、丢帧数） */
#ifndef LOG_CFG_ENABLE_STATS
#define LOG_CFG_ENABLE_STATS            1
#endif

/** 格式化后端选择（0：内置轻量可重入 log_vsnprintf；1：标准库 <stdio.h> vsnprintf） */
#ifndef LOG_CFG_USE_STD_VSNPRINTF
#define LOG_CFG_USE_STD_VSNPRINTF       0
#endif

/** 阻塞写入模式下未注入时间戳时的最大轮询迭代上限，防止无时钟源死循环 */
#ifndef LOG_CFG_BLOCK_SPIN_LIMIT
#define LOG_CFG_BLOCK_SPIN_LIMIT        100000U
#endif

/* ========================================================================= *
 * VT100 终端颜色转义码
 * ========================================================================= */

#define LOG_ANSI_RESET                  "\033[0m"
#define LOG_ANSI_ERROR                  "\033[31m"  /**< 红色 */
#define LOG_ANSI_WARN                   "\033[33m"  /**< 黄色 */
#define LOG_ANSI_INFO                   "\033[32m"  /**< 绿色 */
#define LOG_ANSI_DEBUG                  "\033[36m"  /**< 青色 */
#define LOG_ANSI_VERBOSE                "\033[37m"  /**< 灰白色 */

/* ========================================================================= *
 * 通用返回状态码
 * ========================================================================= */

/**
 * @brief 日志模块通用操作返回状态码
 */
typedef enum
{
    LOG_OK = 0,             /**< 操作成功 */
    LOG_ERR_PARAM,          /**< 参数非法（空指针、长度为 0 或越界） */
    LOG_ERR_NOT_INIT,       /**< 对象未初始化或已反初始化 */
    LOG_ERR_DISABLED,       /**< 通道处于禁用状态 */
    LOG_ERR_FULL,           /**< 缓冲区空间不足或表已满 */
    LOG_ERR_TOO_LARGE,      /**< 单帧数据长度超出通道缓冲区承载上限 */
    LOG_ERR_TIMEOUT,        /**< 阻塞写入等待超时 */
    LOG_ERR_BUSY            /**< 物理端口正忙 */
} log_status_t;

/**
 * @brief 日志等级类型（取值对应 LOG_LEVEL_NONE .. LOG_LEVEL_VERBOSE）
 */
typedef uint8_t log_level_t;

#ifdef __cplusplus
}
#endif

#endif /* LOG_CFG_H */
