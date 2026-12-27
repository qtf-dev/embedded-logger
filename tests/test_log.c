/**
 * @file    test_log.c
 * @brief   embedded-logger 独立 C99 单元测试套件
 */

#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_tests_run    = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond)                                                          \
    do                                                                             \
    {                                                                              \
        if (!(cond))                                                               \
        {                                                                          \
            fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define ASSERT_EQ(a, b)                                                            \
    do                                                                             \
    {                                                                              \
        if ((a) != (b))                                                            \
        {                                                                          \
            fprintf(stderr, "  [FAIL] %s:%d: %s != %s (%llu != %llu)\n",           \
                    __FILE__, __LINE__, #a, #b,                                    \
                    (unsigned long long)(a), (unsigned long long)(b));             \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define ASSERT_STR_EQ(actual, expected)                                            \
    do                                                                             \
    {                                                                              \
        if (strcmp((actual), (expected)) != 0)                                     \
        {                                                                          \
            fprintf(stderr, "  [FAIL] %s:%d: \"%s\" != \"%s\"\n",                  \
                    __FILE__, __LINE__, (actual), (expected));                     \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define RUN_TEST(fn)                                                               \
    do                                                                             \
    {                                                                              \
        int before = g_tests_failed;                                               \
        g_tests_run++;                                                             \
        fn();                                                                      \
        if (g_tests_failed == before)                                              \
        {                                                                          \
            printf("[PASS] %s\n", #fn);                                            \
        }                                                                          \
    } while (0)

/* ========================================================================= *
 * 模拟物理端口（Mock Port）与模拟时钟
 * ========================================================================= */

typedef struct
{
    uint8_t  out[2048];
    size_t   out_len;
    size_t   max_chunk;     /* 模拟硬件单次最大接收字节数（如 USB 64B 或分片发包），0 表示不限 */
    bool     busy;
    int      async_calls;
    int      blocking_calls;
} mock_port_ctx_t;

static uint32_t g_mock_time_ms = 0U;

static uint32_t mock_get_time_ms(void)
{
    return g_mock_time_ms;
}

static size_t mock_write_async(void *ctx, const uint8_t *data, size_t len)
{
    mock_port_ctx_t *m = (mock_port_ctx_t *)ctx;
    m->async_calls++;

    if (m->busy)
    {
        return 0U;
    }

    size_t take = len;
    if ((m->max_chunk > 0U) && (take > m->max_chunk))
    {
        take = m->max_chunk;
    }
    if (take > (sizeof(m->out) - m->out_len))
    {
        take = sizeof(m->out) - m->out_len;
    }

    if (take > 0U)
    {
        memcpy(&m->out[m->out_len], data, take);
        m->out_len += take;
    }
    return take;
}

static size_t mock_write_blocking(void *ctx, const uint8_t *data, size_t len)
{
    mock_port_ctx_t *m = (mock_port_ctx_t *)ctx;
    m->blocking_calls++;

    size_t take = len;
    if (take > (sizeof(m->out) - m->out_len))
    {
        take = sizeof(m->out) - m->out_len;
    }
    if (take > 0U)
    {
        memcpy(&m->out[m->out_len], data, take);
        m->out_len += take;
    }
    return take;
}

static bool mock_is_busy(void *ctx)
{
    mock_port_ctx_t *m = (mock_port_ctx_t *)ctx;
    return m->busy;
}

static void mock_port_reset(mock_port_ctx_t *m)
{
    memset(m, 0, sizeof(*m));
}

/* ========================================================================= *
 * 测试用例集
 * ========================================================================= */

/** 测试 1：内置格式化引擎（整型、十六进制、指针、字符串截断、浮点数与边界值） */
static void test_formatter_core(void)
{
    char buf[64];

    ASSERT_EQ(log_snprintf(buf, sizeof(buf), "%d,%i,%u", -42, 123, 456U), 11U);
    ASSERT_STR_EQ(buf, "-42,123,456");

    ASSERT_EQ(log_snprintf(buf, sizeof(buf), "%05d|%08X|%x", -42, 0x1A2BU, 0xABU), 17U);
    ASSERT_STR_EQ(buf, "-0042|00001A2B|ab");

    ASSERT_EQ(log_snprintf(buf, sizeof(buf), "%c|%s|%.3s|%%", 'Z', (const char *)NULL, "HELLO"), 14U);
    ASSERT_STR_EQ(buf, "Z|(null)|HEL|%");

    ASSERT_EQ(log_snprintf(buf, sizeof(buf), "%ld|%lu", -100000L, 4000000000UL), 18U);
    ASSERT_STR_EQ(buf, "-100000|4000000000");

#if LOG_CFG_ENABLE_FLOAT
    ASSERT_EQ(log_snprintf(buf, sizeof(buf), "%.2f|%.3f|%.0f", 3.14159, -0.005, 9.6), 14U);
    ASSERT_STR_EQ(buf, "3.14|-0.005|10");

    /* NaN 与 Inf 安全格式化（位模式构造，避免 UBSan float-divide-by-zero 告警） */
    uint64_t pinf_bits = 0x7FF0000000000000ULL;
    uint64_t ninf_bits = 0xFFF0000000000000ULL;
    uint64_t qnan_bits = 0x7FF8000000000000ULL;
    double   pinf      = 0.0;
    double   ninf      = 0.0;
    double   qnan      = 0.0;

    memcpy(&pinf, &pinf_bits, sizeof(pinf));
    memcpy(&ninf, &ninf_bits, sizeof(ninf));
    memcpy(&qnan, &qnan_bits, sizeof(qnan));

    (void)log_snprintf(buf, sizeof(buf), "%.2f|%.2f|%.2f", pinf, ninf, qnan);
    ASSERT_STR_EQ(buf, "inf|-inf|nan");
#endif

    /* 小缓冲边界防越界截断 */
    char tiny[6];
    size_t n = log_snprintf(tiny, sizeof(tiny), "ABCDEFGHIJ");
    ASSERT_EQ(n, 5U);
    ASSERT_STR_EQ(tiny, "ABCDE");
}

/** 测试 2：ESP-IDF 风格运行期全局主控等级 + 按 Tag 独立动态分级过滤 */
static void test_runtime_level_and_tag_filter(void)
{
    log_engine_init();
    log_set_master_level(LOG_LEVEL_DEBUG);
    log_set_default_level(LOG_LEVEL_WARN);

    ASSERT_TRUE(log_should_output(LOG_LEVEL_ERROR, "MAIN"));
    ASSERT_TRUE(log_should_output(LOG_LEVEL_WARN, "MAIN"));
    ASSERT_TRUE(!log_should_output(LOG_LEVEL_INFO, "MAIN"));

#if LOG_CFG_ENABLE_TAG_FILTER
    /* 单独把 LCR_DSP 模块调高至 DEBUG，其他模块仍受 WARN 限制 */
    ASSERT_EQ(log_set_tag_level("LCR_DSP", LOG_LEVEL_DEBUG), LOG_OK);
    ASSERT_TRUE(log_should_output(LOG_LEVEL_DEBUG, "LCR_DSP"));
    ASSERT_TRUE(!log_should_output(LOG_LEVEL_INFO, "USB"));

    /* 全局主控拉低至 ERROR 时，所有 Tag 均被一票否决 */
    log_set_master_level(LOG_LEVEL_ERROR);
    ASSERT_TRUE(!log_should_output(LOG_LEVEL_DEBUG, "LCR_DSP"));
    ASSERT_TRUE(log_should_output(LOG_LEVEL_ERROR, "LCR_DSP"));
#else
    ASSERT_EQ(log_set_tag_level("LCR_DSP", LOG_LEVEL_DEBUG), LOG_ERR_DISABLED);
#endif

    /* 通过 "*" 修改所有未配置 Tag 的默认等级 */
    log_set_master_level(LOG_LEVEL_VERBOSE);
    ASSERT_EQ(log_set_tag_level("*", LOG_LEVEL_INFO), LOG_OK);
    ASSERT_TRUE(log_should_output(LOG_LEVEL_INFO, "OTHER"));
    ASSERT_TRUE(!log_should_output(LOG_LEVEL_DEBUG, "OTHER"));
}

/** 测试 3：FRAMED 模式多通道共享同 Port 严格优先级 + 帧原子不交错 + 防饥饿配额 */
static void test_shared_port_priority_and_frame_atomicity(void)
{
    mock_port_ctx_t mctx;
    log_port_t      port;
    log_channel_t   ch_high;
    log_channel_t   ch_low;
    uint8_t         buf_high[128];
    uint8_t         buf_low[128];

    mock_port_reset(&mctx);
    mctx.max_chunk = 3U; /* 故意限制每次物理端口仅收 3 字节，压测半帧保护 */

    log_engine_init();
    log_port_ops_t ops = {mock_write_async, mock_write_blocking, mock_is_busy, &mctx};
    ASSERT_EQ(log_port_init(&port, &ops), LOG_OK);

    log_channel_cfg_t cfg_h;
    memset(&cfg_h, 0, sizeof(cfg_h));
    cfg_h.port        = &port;
    cfg_h.buf         = buf_high;
    cfg_h.buf_size    = sizeof(buf_high);
    cfg_h.mode        = LOG_CH_MODE_FRAMED;
    cfg_h.ovf_policy  = LOG_CH_OVF_DROP_NEW;
    cfg_h.priority    = 0U; /* 最高优先级 */
    cfg_h.burst_limit = 0U; /* 严格优先级：高优全发完再发低优 */

    log_channel_cfg_t cfg_l = cfg_h;
    cfg_l.buf      = buf_low;
    cfg_l.buf_size = sizeof(buf_low);
    cfg_l.priority = 2U; /* 低优先级 */

    ASSERT_EQ(log_channel_init(&ch_high, &cfg_h), LOG_OK);
    ASSERT_EQ(log_channel_init(&ch_low, &cfg_l), LOG_OK);
    ASSERT_EQ(log_register_channel(&ch_low), LOG_OK);
    ASSERT_EQ(log_register_channel(&ch_high), LOG_OK);

    /* 先向低优写入 1 帧，再向高优写入 2 帧 */
    ASSERT_EQ(log_channel_write(&ch_low, "LOW01\n", 6U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);
    ASSERT_EQ(log_channel_write(&ch_high, "HIGH1\n", 6U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);
    ASSERT_EQ(log_channel_write(&ch_high, "HIGH2\n", 6U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);

    while (log_poll() > 0U)
    {
    }

    mctx.out[mctx.out_len] = '\0';
    ASSERT_STR_EQ((const char *)mctx.out, "HIGH1\nHIGH2\nLOW01\n");

    /* 测试防饥饿配额：高优 burst_limit = 1，每发 1 帧高优让出 1 帧低优 */
    mock_port_reset(&mctx);
    mctx.max_chunk      = 4U; /* 跨分片依然保持整帧完整 */
    ch_high.burst_limit = 1U;

    ASSERT_EQ(log_channel_write(&ch_high, "HHHH1\n", 6U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);
    ASSERT_EQ(log_channel_write(&ch_high, "HHHH2\n", 6U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);
    ASSERT_EQ(log_channel_write(&ch_low, "LLLL1\n", 6U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);

    while (log_poll() > 0U)
    {
    }

    mctx.out[mctx.out_len] = '\0';
    ASSERT_STR_EQ((const char *)mctx.out, "HHHH1\nLLLL1\nHHHH2\n");
}

/** 测试 4：FRAMED 整帧覆盖淘汰（VOFA+ JustFloat 满载覆盖不撕裂 4 字节包尾） */
static void test_framed_overwrite_preserves_justfloat_frames(void)
{
    mock_port_ctx_t mctx;
    log_port_t      port;
    log_channel_t   ch_plot;
    /* 每帧 2 个 float(8B) + 尾(4B) + 长度头(2B) = 14B，容量 30B 恰好容纳 2 帧 */
    uint8_t         plot_buf[30];

    mock_port_reset(&mctx);
    log_engine_init();

    log_port_ops_t ops = {mock_write_async, mock_write_blocking, mock_is_busy, &mctx};
    ASSERT_EQ(log_port_init(&port, &ops), LOG_OK);

    log_channel_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port       = &port;
    cfg.buf        = plot_buf;
    cfg.buf_size   = sizeof(plot_buf);
    cfg.mode       = LOG_CH_MODE_FRAMED;
    cfg.ovf_policy = LOG_CH_OVF_OVERWRITE_OLD;
    cfg.priority   = 1U;

    ASSERT_EQ(log_channel_init(&ch_plot, &cfg), LOG_OK);
    ASSERT_EQ(log_register_channel(&ch_plot), LOG_OK);

    float f1[2] = {1.0f, 2.0f};
    float f2[2] = {3.0f, 4.0f};
    float f3[2] = {5.0f, 6.0f};

    /* 连续写入 3 帧：第 1 帧必须被整帧淘汰，剩余完整的第 2 帧与第 3 帧 */
    ASSERT_EQ(log_plot_justfloat(&ch_plot, f1, 2U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);
    ASSERT_EQ(log_plot_justfloat(&ch_plot, f2, 2U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);
    ASSERT_EQ(log_plot_justfloat(&ch_plot, f3, 2U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);

    log_channel_stats_t st;
    ASSERT_EQ(log_channel_get_stats(&ch_plot, &st), LOG_OK);
#if LOG_CFG_ENABLE_STATS
    ASSERT_EQ(st.dropped_frames, 1U);
#endif

    ASSERT_EQ(log_flush(&ch_plot, 0U), LOG_OK);
    ASSERT_EQ(mctx.out_len, 24U); /* 2 帧 * 12 字节 */

    /* 校验第 2 帧与第 3 帧的二进制内容与 00 00 80 7F 包尾完好无损 */
    float got2[2];
    float got3[2];
    memcpy(got2, &mctx.out[0], 8U);
    memcpy(got3, &mctx.out[12], 8U);
    ASSERT_TRUE((got2[0] == 3.0f) && (got2[1] == 4.0f));
    ASSERT_TRUE((got3[0] == 5.0f) && (got3[1] == 6.0f));
    ASSERT_EQ(mctx.out[10], 0x80U);
    ASSERT_EQ(mctx.out[11], 0x7FU);
    ASSERT_EQ(mctx.out[22], 0x80U);
    ASSERT_EQ(mctx.out[23], 0x7FU);
}

/** 测试 5：同步直出、ISR 异步日志、HexDump、阻塞保底与超时保护 */
static void test_modes_hexdump_sync_blocking_isr(void)
{
    mock_port_ctx_t mctx;
    log_port_t      port;
    log_channel_t   ch;
    uint8_t         buf[64];

    mock_port_reset(&mctx);
    g_mock_time_ms = 1234U;
    log_engine_init();
    log_set_timestamp_cb(mock_get_time_ms);
    log_set_master_level(LOG_LEVEL_DEBUG);
    log_set_default_level(LOG_LEVEL_DEBUG);

    log_port_ops_t ops = {mock_write_async, mock_write_blocking, mock_is_busy, &mctx};
    ASSERT_EQ(log_port_init(&port, &ops), LOG_OK);

    log_channel_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port       = &port;
    cfg.buf        = buf;
    cfg.buf_size   = sizeof(buf);
    cfg.mode       = LOG_CH_MODE_FRAMED;
    cfg.ovf_policy = LOG_CH_OVF_DROP_NEW;

    ASSERT_EQ(log_channel_init(&ch, &cfg), LOG_OK);
    ASSERT_EQ(log_register_channel(&ch), LOG_OK);
    log_set_default_channel(&ch);
    log_set_default_plot_channel(&ch);

    /* 1. 同步直出：立即走 blocking 回调，不经过环形缓冲区 */
    LOG_SYNC_E("PANIC", "err=%d", 99);
    ASSERT_EQ(mctx.blocking_calls, 1);
    ASSERT_TRUE(mctx.out_len > 0U);
    mctx.out[mctx.out_len] = '\0';
    ASSERT_TRUE(strstr((const char *)mctx.out, "[E][1234][PANIC]") != NULL);
    ASSERT_TRUE(strstr((const char *)mctx.out, "err=99") != NULL);

    /* 2. ISR 异步日志 */
    mock_port_reset(&mctx);
    LOG_ISR_I("ISR", "tick=%u", 7U);
    ASSERT_EQ(log_flush(&ch, 100U), LOG_OK);
    mctx.out[mctx.out_len] = '\0';
    ASSERT_TRUE(strstr((const char *)mctx.out, "[I][1234][ISR] tick=7") != NULL);

    /* 3. 阻塞写入：连续写入超过 64B 缓冲区总容量的数据，借助内部主动泵送不丢一帧 */
    mock_port_reset(&mctx);
    uint8_t sample[20];
    for (uint8_t i = 0U; i < 20U; i++)
    {
        sample[i] = i;
    }
    ASSERT_EQ(log_hexdump(&ch, "DUMP", sample, sizeof(sample), LOG_WRITE_ASYNC_BLOCKING, 100U), LOG_OK);
    ASSERT_EQ(log_flush(&ch, 100U), LOG_OK);
    mctx.out[mctx.out_len] = '\0';
    ASSERT_TRUE(strstr((const char *)mctx.out, "[HEX:DUMP] len=20:") != NULL);
    ASSERT_TRUE(strstr((const char *)mctx.out, "0000: 00 01 02") != NULL);
    ASSERT_TRUE(strstr((const char *)mctx.out, "0010: 10 11 12 13") != NULL);

    /* 4. 端口持续忙时，阻塞写入应在超时后返回 LOG_ERR_TIMEOUT */
    mctx.busy = true;
    /* 先填满缓冲区 */
    (void)log_channel_write(&ch, "123456789012345678901234567890", 30U, LOG_WRITE_ASYNC_NONBLOCK, 0U);
    (void)log_channel_write(&ch, "123456789012345678901234567890", 30U, LOG_WRITE_ASYNC_NONBLOCK, 0U);
    ASSERT_EQ(log_channel_write(&ch, "OVERFLOW", 8U, LOG_WRITE_ASYNC_BLOCKING, 0U), LOG_ERR_TIMEOUT);
}

/** 测试 6：STREAM 零拷贝模式 + DMA 忙态与 tx_done_isr 接续续传 */
static void test_stream_zero_copy_and_dma_isr_continuation(void)
{
    mock_port_ctx_t mctx;
    log_port_t      port;
    log_channel_t   ch;
    uint8_t         buf[16];

    mock_port_reset(&mctx);
    mctx.max_chunk = 5U;

    log_engine_init();
    log_port_ops_t ops = {mock_write_async, NULL, NULL, &mctx};
    ASSERT_EQ(log_port_init(&port, &ops), LOG_OK);

    log_channel_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port       = &port;
    cfg.buf        = buf;
    cfg.buf_size   = sizeof(buf);
    cfg.mode       = LOG_CH_MODE_STREAM;
    cfg.ovf_policy = LOG_CH_OVF_DROP_NEW;

    ASSERT_EQ(log_channel_init(&ch, &cfg), LOG_OK);
    ASSERT_EQ(log_register_channel(&ch), LOG_OK);

    ASSERT_EQ(log_channel_write(&ch, "0123456789AB", 12U, LOG_WRITE_ASYNC_NONBLOCK, 0U), LOG_OK);

    /* 模拟第一次 DMA 启动后硬件置忙 */
    ASSERT_EQ(log_poll_port(&port), 5U);
    log_port_set_dma_busy(&port, true);
    ASSERT_EQ(log_poll_port(&port), 0U); /* DMA 忙期间不得重复发起发送 */

    /* 模拟 DMA 完成中断触发接续发送 */
    log_port_tx_done_isr(&port);
    ASSERT_EQ(mctx.out_len, 10U);
    log_port_tx_done_isr(&port);
    ASSERT_EQ(mctx.out_len, 12U);

    mctx.out[mctx.out_len] = '\0';
    ASSERT_STR_EQ((const char *)mctx.out, "0123456789AB");
}

int main(void)
{
    RUN_TEST(test_formatter_core);
    RUN_TEST(test_runtime_level_and_tag_filter);
    RUN_TEST(test_shared_port_priority_and_frame_atomicity);
    RUN_TEST(test_framed_overwrite_preserves_justfloat_frames);
    RUN_TEST(test_modes_hexdump_sync_blocking_isr);
    RUN_TEST(test_stream_zero_copy_and_dma_isr_continuation);

    printf("\n测试汇总：共运行 %d 项，失败 %d 项\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
