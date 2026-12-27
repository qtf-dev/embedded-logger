/**
 * @file    log.c
 * @brief   嵌入式多通道日志与波形遥测引擎核心实现 (ISO C99)
 */

#include "log.h"
#include "log_internal.h"
#include <string.h>

/* ========================================================================= *
 * 静态引擎全局状态（零动态内存分配）
 * ========================================================================= */

#if LOG_CFG_ENABLE_TAG_FILTER
typedef struct
{
    char        tag[LOG_CFG_TAG_MAX_LEN];
    log_level_t level;
    bool        in_use;
} log_tag_entry_t;

static log_tag_entry_t s_tag_table[LOG_CFG_MAX_TAG_ENTRIES];
#endif

static log_channel_t    *s_channels[LOG_CFG_MAX_CHANNELS];
static log_channel_t    *s_default_log_ch  = NULL;
static log_channel_t    *s_default_plot_ch = NULL;
static log_timestamp_fn  s_timestamp_cb    = NULL;
static log_yield_fn      s_yield_cb        = NULL;
static volatile log_level_t s_master_level  = LOG_CFG_COMPILE_LEVEL;
static volatile log_level_t s_default_level = LOG_CFG_DEFAULT_RUNTIME_LEVEL;

/** VOFA+ JustFloat 协议固定 4 字节帧尾（IEEE 754 +Inf 小端表示） */
static const uint8_t s_vofa_jf_tail[4] = {0x00U, 0x00U, 0x80U, 0x7FU};

/* ========================================================================= *
 * 内部辅助函数与跨模块钩子
 * ========================================================================= */

uint32_t log_internal_get_time_ms(bool *out_has_clock)
{
    if (s_timestamp_cb != NULL)
    {
        if (out_has_clock != NULL)
        {
            *out_has_clock = true;
        }
        return s_timestamp_cb();
    }

    if (out_has_clock != NULL)
    {
        *out_has_clock = false;
    }
    return 0U;
}

void log_internal_yield(void)
{
    if (s_yield_cb != NULL)
    {
        s_yield_cb();
    }
}

size_t log_internal_poll_port(log_port_t *port)
{
    return log_poll_port(port);
}

static const char *log_extract_filename(const char *path)
{
    const char *last = path;
    const char *p    = path;

    if (path == NULL)
    {
        return "?";
    }

    while (*p != '\0')
    {
        if ((*p == '/') || (*p == '\\'))
        {
            last = p + 1;
        }
        p++;
    }
    return last;
}

static const char *log_level_letter(log_level_t level)
{
    switch (level)
    {
        case LOG_LEVEL_ERROR:
            return "E";
        case LOG_LEVEL_WARN:
            return "W";
        case LOG_LEVEL_INFO:
            return "I";
        case LOG_LEVEL_DEBUG:
            return "D";
        case LOG_LEVEL_VERBOSE:
            return "V";
        default:
            return "?";
    }
}

#if LOG_CFG_ENABLE_COLOR
static const char *log_level_color(log_level_t level)
{
    switch (level)
    {
        case LOG_LEVEL_ERROR:
            return LOG_ANSI_ERROR;
        case LOG_LEVEL_WARN:
            return LOG_ANSI_WARN;
        case LOG_LEVEL_INFO:
            return LOG_ANSI_INFO;
        case LOG_LEVEL_DEBUG:
            return LOG_ANSI_DEBUG;
        case LOG_LEVEL_VERBOSE:
            return LOG_ANSI_VERBOSE;
        default:
            return LOG_ANSI_RESET;
    }
}
#endif

/** 拼装单条日志帧到调用方栈上局部缓冲区（线程安全、可重入） */
static size_t log_format_record(char *buf, size_t buf_size, log_level_t level,
                                const char *tag, const char *file, int line,
                                const char *fmt, va_list args)
{
    size_t offset = 0U;

    if ((buf == NULL) || (buf_size < 2U))
    {
        return 0U;
    }

#if LOG_CFG_ENABLE_COLOR
    offset += log_snprintf(&buf[offset], buf_size - offset, "%s", log_level_color(level));
#endif

    offset += log_snprintf(&buf[offset], buf_size - offset, "[%s]", log_level_letter(level));

#if LOG_CFG_ENABLE_TIMESTAMP
    if (s_timestamp_cb != NULL)
    {
        offset += log_snprintf(&buf[offset], buf_size - offset, "[%lu]",
                               (unsigned long)s_timestamp_cb());
    }
#endif

    if ((tag != NULL) && (tag[0] != '\0'))
    {
        offset += log_snprintf(&buf[offset], buf_size - offset, "[%s]", tag);
    }

    if (file != NULL)
    {
        offset += log_snprintf(&buf[offset], buf_size - offset, "[%s:%d]",
                               log_extract_filename(file), line);
    }

    offset += log_snprintf(&buf[offset], buf_size - offset, " ");

    /* 格式化正文内容，预留尾部颜色复位与 CRLF 空间 */
#if LOG_CFG_ENABLE_COLOR
    const char *tail = LOG_ANSI_RESET "\r\n";
#else
    const char *tail = "\r\n";
#endif
    const size_t tail_len = strlen(tail);

    if (buf_size > (offset + tail_len + 1U))
    {
        size_t body_cap = buf_size - offset - tail_len;
        offset += log_vsnprintf(&buf[offset], body_cap, fmt, args);
    }

    if ((buf_size - offset) > tail_len)
    {
        memcpy(&buf[offset], tail, tail_len);
        offset += tail_len;
        buf[offset] = '\0';
    }

    return offset;
}

/* ========================================================================= *
 * 引擎初始化、钩子注入与通道管理
 * ========================================================================= */

void log_engine_init(void)
{
    memset(s_channels, 0, sizeof(s_channels));
#if LOG_CFG_ENABLE_TAG_FILTER
    memset(s_tag_table, 0, sizeof(s_tag_table));
#endif
    s_default_log_ch  = NULL;
    s_default_plot_ch = NULL;
    s_timestamp_cb    = NULL;
    s_yield_cb        = NULL;
    s_master_level    = LOG_CFG_COMPILE_LEVEL;
    s_default_level   = LOG_CFG_DEFAULT_RUNTIME_LEVEL;
}

void log_set_timestamp_cb(log_timestamp_fn fn)
{
    s_timestamp_cb = fn;
}

void log_set_yield_cb(log_yield_fn fn)
{
    s_yield_cb = fn;
}

log_status_t log_register_channel(log_channel_t *ch)
{
    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }

    /* 防止重复注册同一通道 */
    for (size_t i = 0U; i < LOG_CFG_MAX_CHANNELS; i++)
    {
        if (s_channels[i] == ch)
        {
            return LOG_OK;
        }
    }

    for (size_t i = 0U; i < LOG_CFG_MAX_CHANNELS; i++)
    {
        if (s_channels[i] == NULL)
        {
            s_channels[i] = ch;
            if (s_default_log_ch == NULL)
            {
                s_default_log_ch = ch;
            }
            if (s_default_plot_ch == NULL)
            {
                s_default_plot_ch = ch;
            }
            return LOG_OK;
        }
    }

    return LOG_ERR_FULL;
}

log_status_t log_unregister_channel(log_channel_t *ch)
{
    if (ch == NULL)
    {
        return LOG_ERR_PARAM;
    }

    for (size_t i = 0U; i < LOG_CFG_MAX_CHANNELS; i++)
    {
        if (s_channels[i] == ch)
        {
            if ((ch->port != NULL) && (ch->port->active_ch == ch))
            {
                ch->port->active_ch    = NULL;
                ch->port->active_burst = 0U;
            }
            s_channels[i] = NULL;
            if (s_default_log_ch == ch)
            {
                s_default_log_ch = NULL;
            }
            if (s_default_plot_ch == ch)
            {
                s_default_plot_ch = NULL;
            }
            return LOG_OK;
        }
    }

    return LOG_ERR_PARAM;
}

void log_set_default_channel(log_channel_t *ch)
{
    s_default_log_ch = ch;
}

log_channel_t *log_get_default_channel(void)
{
    return s_default_log_ch;
}

void log_set_default_plot_channel(log_channel_t *ch)
{
    s_default_plot_ch = ch;
}

log_channel_t *log_get_default_plot_channel(void)
{
    return s_default_plot_ch;
}

/* ========================================================================= *
 * 运行期日志等级与按 Tag 过滤控制
 * ========================================================================= */

void log_set_master_level(log_level_t level)
{
    s_master_level = level;
}

log_level_t log_get_master_level(void)
{
    return s_master_level;
}

void log_set_default_level(log_level_t level)
{
    s_default_level = level;
}

log_status_t log_set_tag_level(const char *tag, log_level_t level)
{
    if ((tag == NULL) || (tag[0] == '\0'))
    {
        return LOG_ERR_PARAM;
    }

    if ((tag[0] == '*') && (tag[1] == '\0'))
    {
        s_default_level = level;
        return LOG_OK;
    }

#if LOG_CFG_ENABLE_TAG_FILTER
    size_t free_idx = LOG_CFG_MAX_TAG_ENTRIES;

    for (size_t i = 0U; i < LOG_CFG_MAX_TAG_ENTRIES; i++)
    {
        if (s_tag_table[i].in_use)
        {
            if (strncmp(s_tag_table[i].tag, tag, LOG_CFG_TAG_MAX_LEN - 1U) == 0)
            {
                s_tag_table[i].level = level;
                return LOG_OK;
            }
        }
        else if (free_idx == LOG_CFG_MAX_TAG_ENTRIES)
        {
            free_idx = i;
        }
    }

    if (free_idx == LOG_CFG_MAX_TAG_ENTRIES)
    {
        return LOG_ERR_FULL;
    }

    size_t copy_len = strlen(tag);
    if (copy_len >= LOG_CFG_TAG_MAX_LEN)
    {
        copy_len = LOG_CFG_TAG_MAX_LEN - 1U;
    }
    memcpy(s_tag_table[free_idx].tag, tag, copy_len);
    s_tag_table[free_idx].tag[copy_len] = '\0';
    s_tag_table[free_idx].level         = level;
    s_tag_table[free_idx].in_use        = true;

    return LOG_OK;
#else
    (void)level;
    return LOG_ERR_DISABLED;
#endif
}

log_level_t log_get_tag_level(const char *tag)
{
#if LOG_CFG_ENABLE_TAG_FILTER
    if ((tag != NULL) && (tag[0] != '\0'))
    {
        for (size_t i = 0U; i < LOG_CFG_MAX_TAG_ENTRIES; i++)
        {
            if (s_tag_table[i].in_use &&
                (strncmp(s_tag_table[i].tag, tag, LOG_CFG_TAG_MAX_LEN - 1U) == 0))
            {
                return s_tag_table[i].level;
            }
        }
    }
#else
    (void)tag;
#endif
    return s_default_level;
}

bool log_should_output(log_level_t level, const char *tag)
{
    if ((level == LOG_LEVEL_NONE) || (level > s_master_level))
    {
        return false;
    }
    return (level <= log_get_tag_level(tag));
}

/* ========================================================================= *
 * 核心日志、原始格式化、HexDump 与 VOFA+ 波形输出实现
 * ========================================================================= */

log_status_t log_write(log_channel_t *ch, log_level_t level, const char *tag,
                       const char *file, int line, log_write_mode_t mode,
                       uint32_t timeout_ms, const char *fmt, ...)
{
    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (!ch->enabled)
    {
        return LOG_ERR_DISABLED;
    }
    if (fmt == NULL)
    {
        return LOG_ERR_PARAM;
    }
    if (!log_should_output(level, tag))
    {
        return LOG_OK;
    }

    char    line_buf[LOG_CFG_FMT_BUF_SIZE];
    va_list args;

    va_start(args, fmt);
    size_t len = log_format_record(line_buf, sizeof(line_buf), level, tag, file, line, fmt, args);
    va_end(args);

    return log_channel_write(ch, line_buf, len, mode, timeout_ms);
}

log_status_t log_write_isr(log_channel_t *ch, log_level_t level, const char *tag,
                           const char *fmt, ...)
{
    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (!ch->enabled)
    {
        return LOG_ERR_DISABLED;
    }
    if (fmt == NULL)
    {
        return LOG_ERR_PARAM;
    }
    if (!log_should_output(level, tag))
    {
        return LOG_OK;
    }

    /* 中断上下文使用独立的紧凑栈缓冲并强制异步非阻塞，确保可重入且不阻塞 */
    char    isr_buf[LOG_CFG_ISR_FMT_BUF_SIZE];
    va_list args;

    va_start(args, fmt);
    size_t len = log_format_record(isr_buf, sizeof(isr_buf), level, tag, NULL, 0, fmt, args);
    va_end(args);

    return log_channel_write(ch, isr_buf, len, LOG_WRITE_ASYNC_NONBLOCK, 0U);
}

log_status_t log_printf(log_channel_t *ch, log_write_mode_t mode,
                        uint32_t timeout_ms, const char *fmt, ...)
{
    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (!ch->enabled)
    {
        return LOG_ERR_DISABLED;
    }
    if (fmt == NULL)
    {
        return LOG_ERR_PARAM;
    }

    char    buf[LOG_CFG_FMT_BUF_SIZE];
    va_list args;

    va_start(args, fmt);
    size_t len = log_vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    return log_channel_write(ch, buf, len, mode, timeout_ms);
}

log_status_t log_hexdump(log_channel_t *ch, const char *tag,
                         const uint8_t *data, size_t len,
                         log_write_mode_t mode, uint32_t timeout_ms)
{
    static const char s_hex_map[] = "0123456789ABCDEF";

    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (!ch->enabled)
    {
        return LOG_ERR_DISABLED;
    }
    if ((data == NULL) || (len == 0U))
    {
        return LOG_ERR_PARAM;
    }

    /* 按行分段输出（每行 16 字节），任意长度内存块均不会撑爆栈缓冲 */
    char         line[96];
    log_status_t st;
    size_t       hdr_len;

#if LOG_CFG_ENABLE_COLOR
    hdr_len = log_snprintf(line, sizeof(line), LOG_ANSI_DEBUG "[HEX:%s] len=%lu:" LOG_ANSI_RESET "\r\n",
                           (tag != NULL) ? tag : "", (unsigned long)len);
#else
    hdr_len = log_snprintf(line, sizeof(line), "[HEX:%s] len=%lu:\r\n",
                           (tag != NULL) ? tag : "", (unsigned long)len);
#endif
    st = log_channel_write(ch, line, hdr_len, mode, timeout_ms);
    if (st != LOG_OK)
    {
        return st;
    }

    for (size_t base = 0U; base < len; base += 16U)
    {
        size_t pos   = log_snprintf(line, sizeof(line), "  %04lX: ", (unsigned long)base);
        size_t chunk = ((len - base) > 16U) ? 16U : (len - base);

        for (size_t i = 0U; i < chunk; i++)
        {
            if ((pos + 3U) < sizeof(line))
            {
                uint8_t b    = data[base + i];
                line[pos++]  = s_hex_map[(b >> 4U) & 0x0FU];
                line[pos++]  = s_hex_map[b & 0x0FU];
                line[pos++]  = ' ';
            }
        }

        if ((pos + 2U) < sizeof(line))
        {
            line[pos++] = '\r';
            line[pos++] = '\n';
        }
        line[pos] = '\0';

        st = log_channel_write(ch, line, pos, mode, timeout_ms);
        if (st != LOG_OK)
        {
            return st;
        }
    }

    return LOG_OK;
}

log_status_t log_plot_justfloat(log_channel_t *ch, const float *values, size_t count,
                                log_write_mode_t mode, uint32_t timeout_ms)
{
    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (!ch->enabled)
    {
        return LOG_ERR_DISABLED;
    }
    if ((values == NULL) || (count == 0U))
    {
        return LOG_ERR_PARAM;
    }
    if (count > ((SIZE_MAX - sizeof(s_vofa_jf_tail)) / sizeof(float)))
    {
        return LOG_ERR_TOO_LARGE;
    }

    /* 两段零拷贝原子入队：IEEE 754 float 数组 + 4 字节 JustFloat 包尾 */
    return log_channel_write_parts(ch,
                                   values, count * sizeof(float),
                                   s_vofa_jf_tail, sizeof(s_vofa_jf_tail),
                                   mode, timeout_ms);
}

/* ========================================================================= *
 * 多通道优先级调度器与 DMA 续传实现
 * ========================================================================= */

/** 在指定端口上选出下一轮应发送的最高优先级待发通道（支持可选防饥饿配额） */
static log_channel_t *log_select_channel_for_port(log_port_t *port, const log_channel_t *skip_ch)
{
    log_channel_t *best = NULL;

    for (size_t i = 0U; i < LOG_CFG_MAX_CHANNELS; i++)
    {
        log_channel_t *ch = s_channels[i];
        if ((ch == NULL) || (!ch->initialized) || (ch->port != port) || (ch == skip_ch))
        {
            continue;
        }
        if (!log_channel_has_data(ch))
        {
            continue;
        }
        if ((best == NULL) || (ch->priority < best->priority))
        {
            best = ch;
        }
    }

    return best;
}

size_t log_poll_port(log_port_t *port)
{
    if ((port == NULL) || (!port->initialized) || log_port_is_busy(port))
    {
        return 0U;
    }

    log_channel_t *target = NULL;

    /* 1. 若某通道正处于 FRAMED 帧的半程传输中，强制续传该帧以保障帧原子性 */
    if ((port->active_ch != NULL) && port->active_ch->initialized &&
        (port->active_ch->active_frame_rem > 0U))
    {
        target = port->active_ch;
    }
    else
    {
        /* 2. 防饥饿检查：若当前活跃通道已用完本轮 burst_limit 配额，则礼让同口其他待发通道一次 */
        if ((port->active_ch != NULL) && (port->active_ch->burst_limit > 0U) &&
            (port->active_burst >= port->active_ch->burst_limit))
        {
            target = log_select_channel_for_port(port, port->active_ch);
            if (target != NULL)
            {
                port->active_burst = 0U;
            }
        }

        /* 3. 常规严格优先级仲裁（数值越小优先级越高） */
        if (target == NULL)
        {
            target = log_select_channel_for_port(port, NULL);
        }
    }

    if (target == NULL)
    {
        port->active_ch    = NULL;
        port->active_burst = 0U;
        return 0U;
    }

    if (port->active_ch != target)
    {
        port->active_ch    = target;
        port->active_burst = 0U;
    }

    bool   frame_done = false;
    size_t sent       = log_channel_pump(target, &frame_done);

    if ((sent > 0U) && frame_done)
    {
        if (port->active_burst < UINT16_MAX)
        {
            port->active_burst++;
        }
    }

    return sent;
}

size_t log_poll(void)
{
    log_port_t *visited[LOG_CFG_MAX_CHANNELS];
    size_t      visited_cnt = 0U;
    size_t      total_sent  = 0U;

    for (size_t i = 0U; i < LOG_CFG_MAX_CHANNELS; i++)
    {
        log_channel_t *ch = s_channels[i];
        if ((ch == NULL) || (!ch->initialized) || (ch->port == NULL))
        {
            continue;
        }

        /* 去重：同一物理端口在本轮 log_poll() 内执行一次优先级仲裁与发送 */
        bool seen = false;
        for (size_t v = 0U; v < visited_cnt; v++)
        {
            if (visited[v] == ch->port)
            {
                seen = true;
                break;
            }
        }
        if (seen)
        {
            continue;
        }

        visited[visited_cnt++] = ch->port;
        total_sent += log_poll_port(ch->port);
    }

    return total_sent;
}

void log_port_tx_done_isr(log_port_t *port)
{
    if ((port == NULL) || (!port->initialized))
    {
        return;
    }
    port->dma_busy = false;
    (void)log_poll_port(port);
}

log_status_t log_flush(log_channel_t *ch, uint32_t timeout_ms)
{
    if ((ch == NULL) || (!ch->initialized))
    {
        return LOG_ERR_NOT_INIT;
    }

    bool     has_clock = false;
    uint32_t start_ms  = log_internal_get_time_ms(&has_clock);
    uint32_t spins     = 0U;

    while (log_channel_has_data(ch))
    {
        size_t sent = log_poll_port(ch->port);
        if (sent == 0U)
        {
            log_internal_yield();
        }

        if (has_clock && (timeout_ms > 0U))
        {
            uint32_t now_ms = log_internal_get_time_ms(&has_clock);
            if ((uint32_t)(now_ms - start_ms) >= timeout_ms)
            {
                return LOG_ERR_TIMEOUT;
            }
        }
        else if (sent == 0U)
        {
            spins++;
            if (spins >= LOG_CFG_BLOCK_SPIN_LIMIT)
            {
                return LOG_ERR_TIMEOUT;
            }
        }
    }

    return LOG_OK;
}
