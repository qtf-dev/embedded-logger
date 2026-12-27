/**
 * @file    log_fmt.c
 * @brief   轻量级、可重入、零动态内存的嵌入式格式化引擎实现 (ISO C99)
 */

#include "log_fmt.h"
#include <string.h>

#if LOG_CFG_USE_STD_VSNPRINTF
#include <stdio.h>

size_t log_vsnprintf(char *buf, size_t size, const char *fmt, va_list args)
{
    int ret;

    if ((buf == NULL) || (fmt == NULL) || (size == 0U))
    {
        return 0U;
    }

    ret = vsnprintf(buf, size, fmt, args);
    if (ret <= 0)
    {
        buf[0] = '\0';
        return 0U;
    }

    if ((size_t)ret >= size)
    {
        buf[size - 1U] = '\0';
        return size - 1U;
    }

    return (size_t)ret;
}

#else /* 内置轻量可重入格式化引擎 */

typedef struct
{
    char  *buf;
    size_t max_len; /* size - 1，为结尾 '\0' 预留 1 字节 */
    size_t pos;
} fmt_writer_t;

typedef struct
{
    bool     left_align;
    bool     force_sign;
    bool     zero_pad;
    bool     has_prec;
    uint16_t width;
    uint16_t prec;
} fmt_spec_t;

static void fmt_putc(fmt_writer_t *w, char c)
{
    if (w->pos < w->max_len)
    {
        w->buf[w->pos++] = c;
    }
}

static void fmt_puts_n(fmt_writer_t *w, const char *s, size_t len)
{
    if ((w->pos >= w->max_len) || (len == 0U))
    {
        return;
    }

    size_t remain = w->max_len - w->pos;
    size_t n      = (len < remain) ? len : remain;
    memcpy(&w->buf[w->pos], s, n);
    w->pos += n;
}

static void fmt_repeat(fmt_writer_t *w, char c, size_t count)
{
    while ((count > 0U) && (w->pos < w->max_len))
    {
        w->buf[w->pos++] = c;
        count--;
    }
}

/** 格式化带前缀（如 "-"、"+"、"0x"）和主体字符串的对齐输出 */
static void fmt_emit_padded(fmt_writer_t *w, const fmt_spec_t *spec,
                            const char *prefix, size_t prefix_len,
                            const char *body, size_t body_len)
{
    size_t total = prefix_len + body_len;
    size_t pad   = (spec->width > total) ? ((size_t)spec->width - total) : 0U;

    if (spec->left_align)
    {
        fmt_puts_n(w, prefix, prefix_len);
        fmt_puts_n(w, body, body_len);
        fmt_repeat(w, ' ', pad);
    }
    else if (spec->zero_pad)
    {
        fmt_puts_n(w, prefix, prefix_len);
        fmt_repeat(w, '0', pad);
        fmt_puts_n(w, body, body_len);
    }
    else
    {
        fmt_repeat(w, ' ', pad);
        fmt_puts_n(w, prefix, prefix_len);
        fmt_puts_n(w, body, body_len);
    }
}

/** 将无符号 64 位整数按指定进制（10 或 16）转换为正序 ASCII 字符，返回长度 */
static size_t fmt_u64_to_str(char *out, uint64_t val, unsigned int base, bool upper)
{
    static const char s_digits_lo[] = "0123456789abcdef";
    static const char s_digits_hi[] = "0123456789ABCDEF";
    const char *digits = upper ? s_digits_hi : s_digits_lo;
    char rev[24];
    size_t len = 0U;

    do
    {
        rev[len++] = digits[val % base];
        val /= base;
    } while (val > 0U);

    for (size_t i = 0U; i < len; i++)
    {
        out[i] = rev[len - 1U - i];
    }
    return len;
}

#if LOG_CFG_ENABLE_FLOAT
/** 格式化双精度浮点数（IEEE 754 检测 NaN/Inf，无 <math.h> 依赖） */
static void fmt_emit_float(fmt_writer_t *w, const fmt_spec_t *spec, double val)
{
    uint64_t bits = 0U;
    memcpy(&bits, &val, sizeof(bits));

    const bool     neg = ((bits >> 63U) != 0U);
    const uint32_t exp = (uint32_t)((bits >> 52U) & 0x7FFU);
    const uint64_t man = bits & 0x000FFFFFFFFFFFFFULL;

    const char *prefix     = "";
    size_t      prefix_len = 0U;

    if (neg)
    {
        prefix     = "-";
        prefix_len = 1U;
    }
    else if (spec->force_sign)
    {
        prefix     = "+";
        prefix_len = 1U;
    }

    /* NaN 与 Inf 特殊值处理 */
    if (exp == 0x7FFU)
    {
        fmt_spec_t special_spec = *spec;
        special_spec.zero_pad   = false;
        if (man != 0U)
        {
            fmt_emit_padded(w, &special_spec, "", 0U, "nan", 3U);
        }
        else
        {
            fmt_emit_padded(w, &special_spec, prefix, prefix_len, "inf", 3U);
        }
        return;
    }

    double abs_val = neg ? -val : val;

    /* 精度默认 6 位，最大钳位至 9 位（uint32_t 可无损容纳 10^9） */
    uint16_t prec = spec->has_prec ? spec->prec : 6U;
    if (prec > 9U)
    {
        prec = 9U;
    }

    /* 超大值溢出保护（低于 1e15 < 2^53 确保整数部分在 IEEE-754 double 下精确表示） */
    if (abs_val >= 1.0e15)
    {
        fmt_spec_t ovf_spec = *spec;
        ovf_spec.zero_pad   = false;
        fmt_emit_padded(w, &ovf_spec, prefix, prefix_len, "ovf", 3U);
        return;
    }

    uint32_t scale = 1U;
    for (uint16_t i = 0U; i < prec; i++)
    {
        scale *= 10U;
    }

    /* 四舍五入并拆分整数与小数部分 */
    double   rounded  = abs_val + (0.5 / (double)scale);
    uint64_t int_part = (uint64_t)rounded;
    double   frac_rem = (rounded - (double)int_part) * (double)scale;
    if (frac_rem < 0.0)
    {
        frac_rem = 0.0;
    }
    uint32_t frac_part = (uint32_t)frac_rem;

    if (frac_part >= scale)
    {
        int_part++;
        frac_part -= scale;
    }

    char   body[40];
    size_t body_len = fmt_u64_to_str(body, int_part, 10U, false);

    if (prec > 0U)
    {
        body[body_len++] = '.';
        char   frac_buf[12];
        size_t flen = fmt_u64_to_str(frac_buf, (uint64_t)frac_part, 10U, false);

        /* 小数部分前导补零（例如 0.005 -> "005"） */
        for (size_t z = flen; z < (size_t)prec; z++)
        {
            body[body_len++] = '0';
        }
        memcpy(&body[body_len], frac_buf, flen);
        body_len += flen;
    }

    fmt_emit_padded(w, spec, prefix, prefix_len, body, body_len);
}
#endif /* LOG_CFG_ENABLE_FLOAT */

size_t log_vsnprintf(char *buf, size_t size, const char *fmt, va_list args)
{
    fmt_writer_t w;
    const char  *p = fmt;

    if ((buf == NULL) || (fmt == NULL) || (size == 0U))
    {
        return 0U;
    }

    w.buf     = buf;
    w.max_len = size - 1U;
    w.pos     = 0U;

    while ((*p != '\0') && (w.pos < w.max_len))
    {
        if (*p != '%')
        {
            fmt_putc(&w, *p++);
            continue;
        }

        p++; /* 跳过 '%' */
        if (*p == '\0')
        {
            fmt_putc(&w, '%');
            break;
        }

        fmt_spec_t spec;
        memset(&spec, 0, sizeof(spec));

        /* 1. 解析标志位 */
        for (;;)
        {
            if (*p == '-')
            {
                spec.left_align = true;
                p++;
            }
            else if (*p == '+')
            {
                spec.force_sign = true;
                p++;
            }
            else if (*p == '0')
            {
                spec.zero_pad = true;
                p++;
            }
            else
            {
                break;
            }
        }
        if (spec.left_align)
        {
            spec.zero_pad = false;
        }

        /* 2. 解析最小宽度 */
        while ((*p >= '0') && (*p <= '9'))
        {
            uint32_t acc = ((uint32_t)spec.width * 10U) + (uint32_t)(*p - '0');
            spec.width   = (acc > 255U) ? 255U : (uint16_t)acc;
            p++;
        }

        /* 3. 解析精度 (.N) */
        if (*p == '.')
        {
            spec.has_prec = true;
            p++;
            while ((*p >= '0') && (*p <= '9'))
            {
                uint32_t acc = ((uint32_t)spec.prec * 10U) + (uint32_t)(*p - '0');
                spec.prec    = (acc > 255U) ? 255U : (uint16_t)acc;
                p++;
            }
        }

        /* 4. 解析长度修饰符（l / z） */
        uint8_t len_mod = 0U; /* 0=int, 1=long, 2=size_t */
        if (*p == 'l')
        {
            len_mod = 1U;
            p++;
            if (*p == 'l')
            {
                /* 兼容 %lld / %llu / %llx */
                len_mod = 3U;
                p++;
            }
        }
        else if (*p == 'z')
        {
            len_mod = 2U;
            p++;
        }

        if (*p == '\0')
        {
            fmt_putc(&w, '%');
            break;
        }

        /* 5. 解析转换说明符 */
        switch (*p)
        {
            case 'd':
            case 'i':
            {
                int64_t sval;
                if (len_mod == 1U)
                {
                    sval = (int64_t)va_arg(args, long);
                }
                else if (len_mod == 2U)
                {
                    sval = (int64_t)va_arg(args, ptrdiff_t);
                }
                else if (len_mod == 3U)
                {
                    sval = (int64_t)va_arg(args, long long);
                }
                else
                {
                    sval = (int64_t)va_arg(args, int);
                }

                uint64_t    uval;
                const char *prefix     = "";
                size_t      prefix_len = 0U;

                if (sval < 0)
                {
                    prefix     = "-";
                    prefix_len = 1U;
                    uval       = (uint64_t)(-(sval + 1)) + 1U;
                }
                else
                {
                    if (spec.force_sign)
                    {
                        prefix     = "+";
                        prefix_len = 1U;
                    }
                    uval = (uint64_t)sval;
                }

                char   num_buf[24];
                size_t num_len = fmt_u64_to_str(num_buf, uval, 10U, false);
                fmt_emit_padded(&w, &spec, prefix, prefix_len, num_buf, num_len);
                break;
            }

            case 'u':
            case 'x':
            case 'X':
            {
                uint64_t uval;
                if (len_mod == 1U)
                {
                    uval = (uint64_t)va_arg(args, unsigned long);
                }
                else if (len_mod == 2U)
                {
                    uval = (uint64_t)va_arg(args, size_t);
                }
                else if (len_mod == 3U)
                {
                    uval = (uint64_t)va_arg(args, unsigned long long);
                }
                else
                {
                    uval = (uint64_t)va_arg(args, unsigned int);
                }

                unsigned int base  = (*p == 'u') ? 10U : 16U;
                bool         upper = (*p == 'X');
                char         num_buf[24];
                size_t       num_len = fmt_u64_to_str(num_buf, uval, base, upper);
                fmt_emit_padded(&w, &spec, "", 0U, num_buf, num_len);
                break;
            }

            case 'p':
            {
                uintptr_t ptr_val = (uintptr_t)va_arg(args, const void *);
                char      num_buf[24];
                size_t    num_len = fmt_u64_to_str(num_buf, (uint64_t)ptr_val, 16U, false);
                fmt_emit_padded(&w, &spec, "0x", 2U, num_buf, num_len);
                break;
            }

            case 'c':
            {
                char ch = (char)va_arg(args, int);
                spec.zero_pad = false;
                fmt_emit_padded(&w, &spec, "", 0U, &ch, 1U);
                break;
            }

            case 's':
            {
                const char *s = va_arg(args, const char *);
                if (s == NULL)
                {
                    s = "(null)";
                }
                size_t slen = strlen(s);
                if (spec.has_prec && (slen > (size_t)spec.prec))
                {
                    slen = (size_t)spec.prec;
                }
                spec.zero_pad = false;
                fmt_emit_padded(&w, &spec, "", 0U, s, slen);
                break;
            }

#if LOG_CFG_ENABLE_FLOAT
            case 'f':
            {
                double dval = va_arg(args, double);
                fmt_emit_float(&w, &spec, dval);
                break;
            }
#endif

            case '%':
            {
                fmt_putc(&w, '%');
                break;
            }

            default:
            {
                fmt_putc(&w, '%');
                fmt_putc(&w, *p);
                break;
            }
        }

        p++;
    }

    w.buf[w.pos] = '\0';
    return w.pos;
}

#endif /* LOG_CFG_USE_STD_VSNPRINTF */

size_t log_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list args;
    size_t  len;

    va_start(args, fmt);
    len = log_vsnprintf(buf, size, fmt, args);
    va_end(args);

    return len;
}
