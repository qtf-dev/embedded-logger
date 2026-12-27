/**
 * @file    log_port.h
 * @brief   物理发送端口硬件抽象层 (Port Layer)
 *
 * @details
 * 通过函数指针结构体（依赖注入）抽象 UART、USB CDC、SPI、CAN、SWO/RTT 等物理接口，
 * 同时支持异步非阻塞（含 DMA 完成回调接续）与同步阻塞直出两种发送通路。
 */

#ifndef LOG_PORT_H
#define LOG_PORT_H

#ifdef __cplusplus
extern "C"
{
#endif

#include "log_cfg.h"

/* 前向声明：端口内部用于记录当前正在帧原子发送的活跃通道 */
struct log_channel_s;

/**
 * @brief 异步/非阻塞发送回调
 * @param ctx   用户硬件句柄上下文（如 UART/USB 驱动句柄，可为 NULL）
 * @param data  待发送字节流首地址（发送完成前保持有效，或由驱动立即拷贝至硬件 FIFO）
 * @param len   本次期望发送的字节数
 * @return 实际被硬件接收（或已成功启动 DMA 发送）的字节数；返回 0 表示硬件忙，稍后重试
 */
typedef size_t (*log_port_write_async_fn)(void *ctx, const uint8_t *data, size_t len);

/**
 * @brief 同步/阻塞发送回调（用于启动早期日志、崩溃遗言或强制冲刷）
 * @param ctx   用户硬件句柄上下文
 * @param data  待发送字节流首地址
 * @param len   期望发送的字节数
 * @return 实际发送完成的字节数
 */
typedef size_t (*log_port_write_blocking_fn)(void *ctx, const uint8_t *data, size_t len);

/**
 * @brief 硬件发送忙状态查询回调（可选）
 * @param ctx  用户硬件句柄上下文
 * @return true 表示硬件/DMA 正忙；false 表示空闲可发起下一次发送
 */
typedef bool (*log_port_is_busy_fn)(void *ctx);

/**
 * @brief 物理端口操作接口表（支持放入 Flash 常量区）
 */
typedef struct
{
    log_port_write_async_fn    write_async;     /**< 异步/非阻塞发送回调（必填） */
    log_port_write_blocking_fn write_blocking;  /**< 同步阻塞发送回调（可选，NULL 时回退轮询） */
    log_port_is_busy_fn        is_busy;         /**< 硬件忙查询回调（可选，NULL 视为非忙） */
    void                      *ctx;             /**< 用户硬件上下文指针 */
} log_port_ops_t;

/**
 * @brief 物理端口运行时控制块
 * @warning 请视为私有结构体，通过公开 API 操作。
 */
typedef struct log_port_s
{
    log_port_ops_t        ops;              /**< 硬件发送回调接口 */
    struct log_channel_s *active_ch;        /**< 当前占用该端口发送未完成帧的通道（帧原子仲裁） */
    uint16_t              active_burst;     /**< 当前活跃通道本轮已连续发送帧数（防饥饿配额） */
    volatile bool         dma_busy;         /**< 异步 DMA 发送中标志（由 tx_done_isr 清除） */
    bool                  initialized;      /**< 初始化完成标志 */
} log_port_t;

/**
 * @brief 初始化物理端口对象
 * @param port  端口控制块指针
 * @param ops   端口操作回调表（ops 及 ops->write_async 均不可为 NULL）
 * @return LOG_OK 成功；参数非法返回 LOG_ERR_PARAM
 */
log_status_t log_port_init(log_port_t *port, const log_port_ops_t *ops);

/**
 * @brief 反初始化物理端口对象并清零控制块
 * @param port  端口控制块指针
 */
void log_port_deinit(log_port_t *port);

/**
 * @brief 查询物理端口当前是否处于发送忙状态
 * @param port  端口控制块指针
 * @return true 正忙或未初始化；false 空闲可发送
 */
bool log_port_is_busy(const log_port_t *port);

/**
 * @brief 标记端口已启动异步 DMA 传输（若采用 DMA 完成中断驱动续传）
 * @param port  端口控制块指针
 * @param busy  true 标记忙；false 标记空闲
 */
void log_port_set_dma_busy(log_port_t *port, bool busy);

/**
 * @brief 通过物理端口执行同步阻塞发送（绕过通道环形缓冲区直接写出）
 * @param port  端口控制块指针
 * @param data  待发送数据首地址
 * @param len   数据字节长度
 * @return 实际发送完成的字节数
 */
size_t log_port_write_blocking(log_port_t *port, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* LOG_PORT_H */
