/**
 * @file    log_channel.c
 * @brief   逻辑功能通道抽象层实现：支持 STREAM 零拷贝流与 FRAMED 整帧定界 (ISO C99)
 */

#include "log_channel.h"
#include "log_internal.h"
#include <string.h>

#ifndef SIZE_MAX
    #define SIZE_MAX ((size_t)-1)
#endif

/* ========================================================================= *
 * 通道级并发锁与统计辅助宏
 * ========================================================================= */

#define LOG_CH_FRAME_HDR_SIZE   2U
#define LOG_CH_FRAME_MAX_LEN    65535U

#if RB_CFG_ENABLE_LOCK
#define LOG_CH_LOCK(ch, key)                                          \
    do                                                                \
    {                                                                 \
        (key) = 0U;                                                   \
        if ((ch)->lock_ops != NULL)                                   \
        {                                                             \
            (key) = (ch)->lock_ops->lock((ch)->lock_ops->ctx);        \
        }                                                             \
    } while (0)

#define LOG_CH_UNLOCK(ch, key)                                        \
    do                                                                \
    {                                                                 \
        if ((ch)->lock_ops != NULL)                                   \
        {                                                             \
            (ch)->lock_ops->unlock((ch)->lock_ops->ctx, (key));       \
        }                                                             \
    } while (0)
#else
#define LOG_CH_LOCK(ch, key)   do { (void)(ch); (key) = 0U; } while (0)
#define LOG_CH_UNLOCK(ch, key) do { (void)(ch); (void)(key); } while (0)
#endif

#if LOG_CFG_ENABLE_STATS
static void log_ch_stat_inc_u32(volatile uint32_t *counter, uint32_t delta)
{
    uint32_t cur = *counter;
    if (delta >= (UINT32_MAX - cur))
    {
        *counter = UINT32_MAX;
    }
    else
    {
        *counter = cur + delta;
    }
}
#define LOG_CH_INC_TX_FRAMES(ch, n)     log_ch_stat_inc_u32(&(ch)->tx_frames, (n))
#define LOG_CH_INC_DROPPED(ch, n)       log_ch_stat_inc_u32(&(ch)->dropped_frames, (n))
#define LOG_CH_INC_TX_BYTES(ch, n)      log_ch_stat_inc_u32(&(ch)->tx_bytes, (n))
#else
#define LOG_CH_INC_TX_FRAMES(ch, n)     do { (void)(ch); (void)(n); } while (0)
#define LOG_CH_INC_DROPPED(ch, n)       do { (void)(ch); (void)(n); } while (0)
#define LOG_CH_INC_TX_BYTES(ch, n)      do { (void)(ch); (void)(n); } while (0)
#endif

static bool log_ch_is_valid(const log_channel_t *ch)
{
    return (ch != NULL) && ch->initialized && (ch->port != NULL);
}

/* ========================================================================= *
 * 生命周期与控制接口实现
 * ========================================================================= */

log_status_t log_channel_init(log_channel_t *ch, const log_channel_cfg_t *cfg)
{
    if ((ch == NULL) || (cfg == NULL) || (cfg->port == NULL) || (!cfg->port->initialized) ||
        (cfg->buf == NULL))
    {
        return LOG_ERR_PARAM;
    }

    if ((cfg->mode == LOG_CH_MODE_FRAMED) && (cfg->buf_size < (LOG_CH_FRAME_HDR_SIZE + 2U)))
    {
        return LOG_ERR_PARAM;
    }
    if ((cfg->mode == LOG_CH_MODE_STREAM) && (cfg->buf_size == 0U))
    {
        return LOG_ERR_PARAM;
    }

#if RB_CFG_ENABLE_LOCK
    if ((cfg->lock_ops != NULL) &&
        ((cfg->lock_ops->lock == NULL) || (cfg->lock_ops->unlock == NULL)))
    {
        return LOG_ERR_PARAM;
    }
#endif

    memset(ch, 0, sizeof(*ch));

    /* 底层 rb_t 不再二次加锁，由通道级 lock_ops 保证“帧头 + 载荷”单事务原子性 */
    if (rb_init(&ch->rb, cfg->buf, cfg->buf_size, sizeof(uint8_t)) != RB_OK)
    {
        return LOG_ERR_PARAM;
    }

    ch->port        = cfg->port;
#if RB_CFG_ENABLE_LOCK
    ch->lock_ops    = cfg->lock_ops;
#endif
    ch->mode        = cfg->mode;
    ch->ovf_policy  = cfg->ovf_policy;
    ch->priority    = cfg->priority;
    ch->burst_limit = cfg->burst_limit;
    ch->enabled     = true;
    ch->initialized = true;

    return LOG_OK;
}

void log_channel_deinit(log_channel_t *ch)
{
    if (ch == NULL)
    {
        return;
    }
    rb_deinit(&ch->rb);
    memset(ch, 0, sizeof(*ch));
}

void log_channel_set_enable(log_channel_t *ch, bool enable)
{
    if (!log_ch_is_valid(ch))
    {
        return;
    }
    ch->enabled = enable;
}

bool log_channel_is_enabled(const log_channel_t *ch)
{
    if (!log_ch_is_valid(ch))
    {
        return false;
    }
    return ch->enabled;
}

void log_channel_set_priority(log_channel_t *ch, uint8_t priority)
{
    if (!log_ch_is_valid(ch))
    {
        return;
    }
    ch->priority = priority;
}

log_status_t log_channel_reset(log_channel_t *ch)
{
    uintptr_t key;

    if (!log_ch_is_valid(ch))
    {
        return LOG_ERR_NOT_INIT;
    }

    LOG_CH_LOCK(ch, key);
    (void)rb_reset(&ch->rb);
    ch->active_frame_rem = 0U;
    LOG_CH_UNLOCK(ch, key);

    return LOG_OK;
}

/* ========================================================================= *
 * 内部单次非阻塞入队尝试（在通道锁内完成）
 * ========================================================================= */

static log_status_t log_ch_try_enqueue(log_channel_t *ch,
                                       const uint8_t *p1, size_t len1,
                                       const uint8_t *p2, size_t len2,
                                       bool allow_overwrite)
{
    uintptr_t key;
    const size_t payload_len = len1 + len2;
    const size_t cap         = rb_get_capacity(&ch->rb);

    if (ch->mode == LOG_CH_MODE_FRAMED)
    {
        if ((payload_len > LOG_CH_FRAME_MAX_LEN) ||
            ((payload_len + LOG_CH_FRAME_HDR_SIZE) > cap))
        {
            LOG_CH_LOCK(ch, key);
            LOG_CH_INC_DROPPED(ch, 1U);
            LOG_CH_UNLOCK(ch, key);
            return LOG_ERR_TOO_LARGE;
        }

        const size_t total_need = payload_len + LOG_CH_FRAME_HDR_SIZE;

        LOG_CH_LOCK(ch, key);

        if (rb_get_free(&ch->rb) < total_need)
        {
            if (allow_overwrite && (ch->ovf_policy == LOG_CH_OVF_OVERWRITE_OLD) &&
                (ch->active_frame_rem == 0U))
            {
                /* 仅在无正在发送的在途帧时按整帧淘汰最旧数据，避免踩踏在途 DMA/USB 读指针 */
                while (rb_get_free(&ch->rb) < total_need)
                {
                    uint8_t old_hdr[LOG_CH_FRAME_HDR_SIZE];
                    if (!rb_pop_exact(&ch->rb, old_hdr, LOG_CH_FRAME_HDR_SIZE))
                    {
                        break;
                    }
                    size_t old_len = (size_t)old_hdr[0] | ((size_t)old_hdr[1] << 8U);
                    (void)rb_skip(&ch->rb, old_len);
                    LOG_CH_INC_DROPPED(ch, 1U);
                }
            }
        }

        if (rb_get_free(&ch->rb) < total_need)
        {
            LOG_CH_UNLOCK(ch, key);
            return LOG_ERR_FULL;
        }

        uint8_t hdr[LOG_CH_FRAME_HDR_SIZE];
        hdr[0] = (uint8_t)(payload_len & 0xFFU);
        hdr[1] = (uint8_t)((payload_len >> 8U) & 0xFFU);

        (void)rb_push_batch(&ch->rb, hdr, LOG_CH_FRAME_HDR_SIZE);
        if (len1 > 0U)
        {
            (void)rb_push_batch(&ch->rb, p1, len1);
        }
        if (len2 > 0U)
        {
            (void)rb_push_batch(&ch->rb, p2, len2);
        }

        LOG_CH_INC_TX_FRAMES(ch, 1U);
        LOG_CH_UNLOCK(ch, key);
        return LOG_OK;
    }

    /* LOG_CH_MODE_STREAM 模式 */
    if (payload_len > cap)
    {
        LOG_CH_LOCK(ch, key);
        LOG_CH_INC_DROPPED(ch, 1U);
        LOG_CH_UNLOCK(ch, key);
        return LOG_ERR_TOO_LARGE;
    }

    LOG_CH_LOCK(ch, key);

    if (rb_get_free(&ch->rb) < payload_len)
    {
        if (allow_overwrite && (ch->ovf_policy == LOG_CH_OVF_OVERWRITE_OLD) &&
            (!ch->port->dma_busy))
        {
            if (len1 > 0U)
            {
                (void)rb_push_batch_overwrite(&ch->rb, p1, len1);
            }
            if (len2 > 0U)
            {
                (void)rb_push_batch_overwrite(&ch->rb, p2, len2);
            }
            LOG_CH_INC_DROPPED(ch, 1U);
            LOG_CH_INC_TX_FRAMES(ch, 1U);
            LOG_CH_UNLOCK(ch, key);
            return LOG_OK;
        }

        LOG_CH_UNLOCK(ch, key);
        return LOG_ERR_FULL;
    }

    if (len1 > 0U)
    {
        (void)rb_push_batch(&ch->rb, p1, len1);
    }
    if (len2 > 0U)
    {
        (void)rb_push_batch(&ch->rb, p2, len2);
    }

    LOG_CH_INC_TX_FRAMES(ch, 1U);
    LOG_CH_UNLOCK(ch, key);
    return LOG_OK;
}

/* ========================================================================= *
 * 公开写入与零拷贝泵送接口实现
 * ========================================================================= */

log_status_t log_channel_write_parts(log_channel_t *ch,
                                     const void *part1, size_t len1,
                                     const void *part2, size_t len2,
                                     log_write_mode_t mode, uint32_t timeout_ms)
{
    if (!log_ch_is_valid(ch))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (!ch->enabled)
    {
        return LOG_ERR_DISABLED;
    }
    if (((len1 > 0U) && (part1 == NULL)) || ((len2 > 0U) && (part2 == NULL)))
    {
        return LOG_ERR_PARAM;
    }
    if ((len1 == 0U) && (len2 == 0U))
    {
        return LOG_OK;
    }
    if (len1 > (SIZE_MAX - len2))
    {
        return LOG_ERR_TOO_LARGE;
    }

    const uint8_t *p1 = (const uint8_t *)part1;
    const uint8_t *p2 = (const uint8_t *)part2;

    /* 1. 同步阻塞直出：绕过环形缓冲区，直接调用底层物理口同步写出 */
    if (mode == LOG_WRITE_SYNC_DIRECT)
    {
        size_t sent1 = (len1 > 0U) ? log_port_write_blocking(ch->port, p1, len1) : 0U;
        size_t sent2 = (len2 > 0U) ? log_port_write_blocking(ch->port, p2, len2) : 0U;
        uintptr_t key;
        LOG_CH_LOCK(ch, key);
        LOG_CH_INC_TX_FRAMES(ch, 1U);
        LOG_CH_INC_TX_BYTES(ch, (uint32_t)(sent1 + sent2));
        LOG_CH_UNLOCK(ch, key);
        return ((sent1 == len1) && (sent2 == len2)) ? LOG_OK : LOG_ERR_TIMEOUT;
    }

    /* 2. 异步非阻塞模式（默认，ISR 安全） */
    if (mode == LOG_WRITE_ASYNC_NONBLOCK)
    {
        log_status_t st = log_ch_try_enqueue(ch, p1, len1, p2, len2, true);
        if (st == LOG_ERR_FULL)
        {
            uintptr_t key;
            LOG_CH_LOCK(ch, key);
            LOG_CH_INC_DROPPED(ch, 1U);
            LOG_CH_UNLOCK(ch, key);
        }
        return st;
    }

    /* 3. 异步阻塞等待模式（空间不足时主动泵送端口并等待，不丢弃旧数据） */
    bool     has_clock = false;
    uint32_t start_ms  = log_internal_get_time_ms(&has_clock);
    uint32_t spins     = 0U;

    for (;;)
    {
        log_status_t st = log_ch_try_enqueue(ch, p1, len1, p2, len2, false);
        if (st != LOG_ERR_FULL)
        {
            return st;
        }

        /* 主动泵送所在端口以释放缓冲区，避免单线程裸机死锁 */
        (void)log_internal_poll_port(ch->port);
        log_internal_yield();

        if (has_clock && (timeout_ms > 0U))
        {
            uint32_t now_ms = log_internal_get_time_ms(&has_clock);
            if ((uint32_t)(now_ms - start_ms) >= timeout_ms)
            {
                break;
            }
        }
        else
        {
            spins++;
            if (spins >= LOG_CFG_BLOCK_SPIN_LIMIT)
            {
                break;
            }
        }
    }

    {
        uintptr_t key;
        LOG_CH_LOCK(ch, key);
        LOG_CH_INC_DROPPED(ch, 1U);
        LOG_CH_UNLOCK(ch, key);
    }
    return LOG_ERR_TIMEOUT;
}

log_status_t log_channel_write(log_channel_t *ch, const void *data, size_t len,
                               log_write_mode_t mode, uint32_t timeout_ms)
{
    return log_channel_write_parts(ch, data, len, NULL, 0U, mode, timeout_ms);
}

bool log_channel_has_data(const log_channel_t *ch)
{
    uintptr_t key;
    bool      ready = false;

    if (!log_ch_is_valid(ch))
    {
        return false;
    }

    LOG_CH_LOCK(ch, key);
    if (ch->mode == LOG_CH_MODE_STREAM)
    {
        ready = (!rb_is_empty(&ch->rb));
    }
    else
    {
        if (ch->active_frame_rem > 0U)
        {
            ready = true;
        }
        else
        {
            uint8_t hdr[LOG_CH_FRAME_HDR_SIZE];
            if (rb_peek_at(&ch->rb, 0U, hdr, LOG_CH_FRAME_HDR_SIZE) == LOG_CH_FRAME_HDR_SIZE)
            {
                size_t frame_len = (size_t)hdr[0] | ((size_t)hdr[1] << 8U);
                if (rb_get_used(&ch->rb) >= (LOG_CH_FRAME_HDR_SIZE + frame_len))
                {
                    ready = true;
                }
            }
        }
    }
    LOG_CH_UNLOCK(ch, key);

    return ready;
}

size_t log_channel_pump(log_channel_t *ch, bool *out_frame_done)
{
    uintptr_t   key;
    const void *ptr      = NULL;
    size_t      send_len = 0U;

    if (out_frame_done != NULL)
    {
        *out_frame_done = false;
    }

    if (!log_ch_is_valid(ch) || log_port_is_busy(ch->port))
    {
        return 0U;
    }

    /* 第一步（持锁）：零拷贝获取当前物理连续发送段指针 */
    LOG_CH_LOCK(ch, key);

    if (ch->mode == LOG_CH_MODE_STREAM)
    {
        send_len = rb_read_claim(&ch->rb, &ptr);
    }
    else
    {
        if (ch->active_frame_rem == 0U)
        {
            uint8_t hdr[LOG_CH_FRAME_HDR_SIZE];
            if (rb_peek_at(&ch->rb, 0U, hdr, LOG_CH_FRAME_HDR_SIZE) == LOG_CH_FRAME_HDR_SIZE)
            {
                size_t frame_len = (size_t)hdr[0] | ((size_t)hdr[1] << 8U);
                /* 仅当整帧载荷已全部就绪时才开始发送，保证无锁 SPSC 下不读半帧 */
                if (rb_get_used(&ch->rb) >= (LOG_CH_FRAME_HDR_SIZE + frame_len))
                {
                    (void)rb_skip(&ch->rb, LOG_CH_FRAME_HDR_SIZE);
                    ch->active_frame_rem = frame_len;
                }
            }
        }

        if (ch->active_frame_rem > 0U)
        {
            size_t lin = rb_read_claim(&ch->rb, &ptr);
            send_len   = (lin < ch->active_frame_rem) ? lin : ch->active_frame_rem;
        }
    }

    LOG_CH_UNLOCK(ch, key);

    if ((send_len == 0U) || (ptr == NULL))
    {
        return 0U;
    }

    /* 第二步（释放锁后执行硬件 I/O）：直接零拷贝递交给物理端口 */
    size_t sent = ch->port->ops.write_async(ch->port->ops.ctx, (const uint8_t *)ptr, send_len);
    if (sent > send_len)
    {
        sent = send_len;
    }

    if (sent == 0U)
    {
        return 0U;
    }

    /* 第三步（持锁）：提交已发送字节并更新帧剩余计数 */
    LOG_CH_LOCK(ch, key);

    (void)rb_read_commit(&ch->rb, sent);
    LOG_CH_INC_TX_BYTES(ch, (uint32_t)sent);

    if (ch->mode == LOG_CH_MODE_STREAM)
    {
        if (out_frame_done != NULL)
        {
            *out_frame_done = true;
        }
    }
    else
    {
        ch->active_frame_rem = (sent <= ch->active_frame_rem) ? (ch->active_frame_rem - sent) : 0U;
        if ((ch->active_frame_rem == 0U) && (out_frame_done != NULL))
        {
            *out_frame_done = true;
        }
    }

    LOG_CH_UNLOCK(ch, key);
    return sent;
}

log_status_t log_channel_get_stats(const log_channel_t *ch, log_channel_stats_t *out_stats)
{
    uintptr_t  key;
    rb_stats_t rb_st;

    if (!log_ch_is_valid(ch))
    {
        return LOG_ERR_NOT_INIT;
    }
    if (out_stats == NULL)
    {
        return LOG_ERR_PARAM;
    }

    LOG_CH_LOCK(ch, key);
    (void)rb_get_stats(&ch->rb, &rb_st);
#if LOG_CFG_ENABLE_STATS
    uint32_t tx_f  = ch->tx_frames;
    uint32_t drp_f = ch->dropped_frames;
    uint32_t tx_b  = ch->tx_bytes;
#else
    uint32_t tx_f  = 0U;
    uint32_t drp_f = 0U;
    uint32_t tx_b  = 0U;
#endif
    LOG_CH_UNLOCK(ch, key);

    out_stats->rb_used        = rb_st.used;
    out_stats->rb_free        = rb_st.free;
    out_stats->rb_capacity    = rb_st.capacity;
    out_stats->rb_peak_used   = rb_st.peak_used;
    out_stats->tx_frames      = tx_f;
    out_stats->dropped_frames = drp_f;
    out_stats->tx_bytes       = tx_b;

    return LOG_OK;
}

void log_channel_reset_stats(log_channel_t *ch)
{
    uintptr_t key;

    if (!log_ch_is_valid(ch))
    {
        return;
    }

    LOG_CH_LOCK(ch, key);
    rb_reset_stats(&ch->rb);
#if LOG_CFG_ENABLE_STATS
    ch->tx_frames      = 0U;
    ch->dropped_frames = 0U;
    ch->tx_bytes       = 0U;
#endif
    LOG_CH_UNLOCK(ch, key);
}
