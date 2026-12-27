/**
 * @file    log_channel.h
 * @brief   逻辑功能通道抽象层 (Channel Layer)，依赖 embedded-ring-buffer
 *
 * @details
 * 每个通道独立维护一个底层环形缓冲区（rb_t），支持：
 * - STREAM 模式：裸字节流存储，直接通过 rb_read_claim/rb_read_commit 实现零拷贝 DMA 发送；
 * - FRAMED 模式：2 字节长度前缀帧定界，保证多通道复用同一物理 Port 时帧完整不交错，
 *                并支持覆盖写模式按“整帧”淘汰最旧数据而不撕裂二进制帧结构；
 * - 可选并发锁注入（复用 rb_lock_ops_t），支持无锁 SPSC、裸机中断安全与 RTOS 多任务并发。
 */

#ifndef LOG_CHANNEL_H
#define LOG_CHANNEL_H

#ifdef __cplusplus
extern "C"
{
#endif

#include "log_cfg.h"
#include "log_port.h"

/* ========================================================================= *
 * 依赖校验：强制检查 embedded-ring-buffer 头文件及版本
 * ========================================================================= */

#if defined(__has_include)
    #if !__has_include("ring_buffer.h")
        #error "embedded-logger 依赖 embedded-ring-buffer (ring_buffer.h)，请将 RingBuffer/inc 加入头文件搜索路径。"
    #endif
#endif

#include "ring_buffer.h"

#if !defined(RB_VERSION_MAJOR) || (RB_VERSION_MAJOR < 1U)
    #error "embedded-logger 需要 embedded-ring-buffer >= v1.0.0，请升级 RingBuffer 组件。"
#endif

/* ========================================================================= *
 * 通道模式、策略与写入语义定义
 * ========================================================================= */

/**
 * @brief 通道底层数据组织模式
 */
typedef enum
{
    LOG_CH_MODE_STREAM = 0,     /**< 纯字节流模式：零帧头开销，支持零拷贝线性块发送 */
    LOG_CH_MODE_FRAMED          /**< 帧定界模式：2B 长度头，保证共享端口整帧不交错及整帧覆盖淘汰 */
} log_ch_mode_t;

/**
 * @brief 缓冲区满载时的溢出处理策略
 */
typedef enum
{
    LOG_CH_OVF_DROP_NEW = 0,    /**< 丢弃新帧，保留缓冲区内已有历史数据 */
    LOG_CH_OVF_OVERWRITE_OLD    /**< 覆盖淘汰最旧数据（FRAMED 模式下按整帧淘汰） */
} log_ch_ovf_policy_t;

/**
 * @brief 通道写入执行模式（正交组合异步/同步、非阻塞/阻塞）
 */
typedef enum
{
    LOG_WRITE_ASYNC_NONBLOCK = 0,   /**< 异步非阻塞入队，立即返回（中断安全，默认） */
    LOG_WRITE_ASYNC_BLOCKING,       /**< 异步阻塞入队，满载时等待至腾出空间或超时（仅任务/主循环） */
    LOG_WRITE_SYNC_DIRECT           /**< 同步阻塞直出，绕过环形缓冲区直接写物理端口（启动/故障现场） */
} log_write_mode_t;

/**
 * @brief 通道初始化配置结构体
 */
typedef struct
{
    log_port_t          *port;          /**< 绑定的物理端口（必填） */
    void                *buf;           /**< 用户静态分配的环形缓冲区存储区（必填） */
    size_t               buf_size;      /**< 存储区字节容量（STREAM >= 1，FRAMED >= 4） */
    log_ch_mode_t        mode;          /**< 存储模式：STREAM 或 FRAMED */
    log_ch_ovf_policy_t  ovf_policy;    /**< 溢出策略：DROP_NEW 或 OVERWRITE_OLD */
    uint8_t              priority;      /**< 调度优先级：0 最高，数值越大优先级越低 */
    uint16_t             burst_limit;   /**< 防饥饿配额：0 表示严格优先级；N 表示单轮最多连发 N 帧 */
#if RB_CFG_ENABLE_LOCK
    const rb_lock_ops_t *lock_ops;      /**< 可选并发锁钩子（NULL 表示无锁 SPSC；多生产者/覆盖写建议配置） */
#endif
} log_channel_cfg_t;

/**
 * @brief 通道运行期诊断统计快照
 */
typedef struct
{
    size_t   rb_used;           /**< 底层环形缓冲区当前已用字节数 */
    size_t   rb_free;           /**< 底层环形缓冲区当前剩余字节数 */
    size_t   rb_capacity;       /**< 底层环形缓冲区总容量 */
    size_t   rb_peak_used;      /**< 底层环形缓冲区历史峰值占用 */
    uint32_t tx_frames;         /**< 累计成功入队/发送的帧数（裁剪统计时为 0） */
    uint32_t dropped_frames;    /**< 累计丢弃或被覆盖淘汰的帧数（裁剪统计时为 0） */
    uint32_t tx_bytes;          /**< 累计通过物理端口成功发出的总字节数（裁剪统计时为 0） */
} log_channel_stats_t;

/**
 * @brief 逻辑功能通道控制块
 * @warning 请视为私有结构体，始终通过公开 API 访问。
 */
typedef struct log_channel_s
{
    rb_t                 rb;                /**< 底层依赖的环形缓冲区控制块 */
    log_port_t          *port;              /**< 绑定的物理发送端口 */
#if RB_CFG_ENABLE_LOCK
    const rb_lock_ops_t *lock_ops;          /**< 通道级并发锁钩子（保证帧头+载荷单事务原子性） */
#endif
    log_ch_mode_t        mode;              /**< 数据组织模式 */
    log_ch_ovf_policy_t  ovf_policy;        /**< 满载溢出策略 */
    uint8_t              priority;          /**< 调度优先级（0 最高） */
    uint16_t             burst_limit;       /**< 单轮最大连发帧配额（0 表示无限制严格优先级） */
    size_t               active_frame_rem;  /**< FRAMED 模式下当前正在传输帧的剩余字节数 */
    volatile bool        enabled;           /**< 通道运行期使能开关（false 时静默忽略写入） */
    bool                 initialized;       /**< 初始化完成标志 */
#if LOG_CFG_ENABLE_STATS
    volatile uint32_t    tx_frames;         /**< 累计入队帧数 */
    volatile uint32_t    dropped_frames;    /**< 累计丢弃/被覆盖帧数 */
    volatile uint32_t    tx_bytes;          /**< 累计实际发出字节数 */
#endif
} log_channel_t;

/* ========================================================================= *
 * 通道生命周期与控制接口
 * ========================================================================= */

/**
 * @brief 初始化逻辑功能通道
 * @param ch   通道控制块指针
 * @param cfg  通道初始化配置
 * @return LOG_OK 成功；参数非法返回 LOG_ERR_PARAM
 */
log_status_t log_channel_init(log_channel_t *ch, const log_channel_cfg_t *cfg);

/**
 * @brief 反初始化逻辑功能通道并清零控制块
 * @param ch  通道控制块指针
 */
void log_channel_deinit(log_channel_t *ch);

/**
 * @brief 动态开启或静默关闭指定通道
 * @note  单物理端口切换“波形独占”或“日志调试”模式时，可直接通过本接口开关对应通道。
 */
void log_channel_set_enable(log_channel_t *ch, bool enable);

/**
 * @brief 查询通道当前是否处于使能状态
 */
bool log_channel_is_enabled(const log_channel_t *ch);

/**
 * @brief 动态调整通道调度优先级（0 最高，数值越大优先级越低）
 */
void log_channel_set_priority(log_channel_t *ch, uint8_t priority);

/**
 * @brief 清空通道环形缓冲区内未发送的积压数据
 */
log_status_t log_channel_reset(log_channel_t *ch);

/* ========================================================================= *
 * 通道数据写入与零拷贝泵送接口
 * ========================================================================= */

/**
 * @brief 向通道写入单段连续数据（支持异步非阻塞、异步阻塞、同步直出）
 * @param ch          目标通道
 * @param data        数据首地址
 * @param len         数据字节长度
 * @param mode        写入执行模式
 * @param timeout_ms  阻塞模式超时时间（毫秒；0 表示使用默认自旋上限；非阻塞模式忽略）
 * @return LOG_OK 成功，或对应错误状态码
 */
log_status_t log_channel_write(log_channel_t *ch, const void *data, size_t len,
                               log_write_mode_t mode, uint32_t timeout_ms);

/**
 * @brief 向通道原子写入两段拼接数据（免中间暂存拼接，如二进制载荷 + 协议包尾）
 * @param ch          目标通道
 * @param part1       第一段数据首地址
 * @param len1        第一段字节长度
 * @param part2       第二段数据首地址（可为 NULL 当 len2 == 0）
 * @param len2        第二段字节长度
 * @param mode        写入执行模式
 * @param timeout_ms  阻塞模式超时时间（毫秒）
 * @return LOG_OK 成功，或对应错误状态码
 */
log_status_t log_channel_write_parts(log_channel_t *ch,
                                     const void *part1, size_t len1,
                                     const void *part2, size_t len2,
                                     log_write_mode_t mode, uint32_t timeout_ms);

/**
 * @brief 从通道零拷贝泵送一段数据至其绑定的物理端口
 * @param ch              目标通道
 * @param out_frame_done  输出标志（可选）：FRAMED 模式下若本次调用恰好发完一整帧则置 true；
 *                        STREAM 模式下有字节发出即置 true
 * @return 本次实际被物理端口接收的字节数（0 表示无数据可发或端口忙）
 */
size_t log_channel_pump(log_channel_t *ch, bool *out_frame_done);

/**
 * @brief 查询通道当前是否有待发送的完整数据
 */
bool log_channel_has_data(const log_channel_t *ch);

/**
 * @brief 获取通道运行期诊断统计快照
 */
log_status_t log_channel_get_stats(const log_channel_t *ch, log_channel_stats_t *out_stats);

/**
 * @brief 清零通道统计计数及底层 RingBuffer 诊断计数
 */
void log_channel_reset_stats(log_channel_t *ch);

#ifdef __cplusplus
}
#endif

#endif /* LOG_CHANNEL_H */
