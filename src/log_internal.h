/**
 * @file    log_internal.h
 * @brief   日志组件内部跨模块协作接口（非公开头文件）
 */

#ifndef LOG_INTERNAL_H
#define LOG_INTERNAL_H

#include "log_cfg.h"
#include "log_port.h"

/** 获取引擎当前注入的毫秒时间戳（未注入时返回 0，out_has_clock 置 false） */
uint32_t log_internal_get_time_ms(bool *out_has_clock);

/** 调用引擎注入的让出回调（未注入时为空操作） */
void log_internal_yield(void);

/** 驱动指定物理端口泵送一轮数据（供阻塞写入与冲刷循环调用，防止裸机死锁） */
size_t log_internal_poll_port(log_port_t *port);

#endif /* LOG_INTERNAL_H */
