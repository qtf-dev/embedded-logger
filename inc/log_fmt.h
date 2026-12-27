/**
 * @file    log_fmt.h
 * @brief   轻量级、可重入、零动态内存的嵌入式格式化引擎接口 (ISO C99)
 *
 * @details
 * 支持常用格式说明符：
 * - 整型：%d / %i / %u / %x / %X（支持 l 长度修饰符 %ld / %lu / %lx / %lX 及 %zu / %zd）
 * - 字符与字符串：%c / %s / %p / %%
 * - 浮点型：%f（受 LOG_CFG_ENABLE_FLOAT 控制，支持宽度、补零与 %.Nf 精度，处理 NaN/Inf）
 * - 标志与宽度：支持 '0' 补零、'+' 显式正号、'-' 左对齐与数值宽度（如 %08X、%05d、%.3f）
 *
 * 任何情况下只要 size > 0，输出缓冲区必然以 '\0' 结尾，杜绝越界写入。
 */

#ifndef LOG_FMT_H
#define LOG_FMT_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdarg.h>
#include <stddef.h>
#include "log_cfg.h"

/**
 * @brief 可变参数列表格式化输出到指定缓冲区
 * @param buf   目标字符缓冲区
 * @param size  目标缓冲区总字节容量（包含结尾 '\0'）
 * @param fmt   格式控制字符串
 * @param args  可变参数列表
 * @return 实际写入 buf 的字符个数（不包含结尾 '\0'，恒小于 size）
 */
size_t log_vsnprintf(char *buf, size_t size, const char *fmt, va_list args);

/**
 * @brief 可变参数格式化输出到指定缓冲区
 * @param buf   目标字符缓冲区
 * @param size  目标缓冲区总字节容量（包含结尾 '\0'）
 * @param fmt   格式控制字符串
 * @return 实际写入 buf 的字符个数（不包含结尾 '\0'，恒小于 size）
 */
size_t log_snprintf(char *buf, size_t size, const char *fmt, ...);

#ifdef __cplusplus
}
#endif

#endif /* LOG_FMT_H */
