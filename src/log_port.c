/**
 * @file    log_port.c
 * @brief   物理发送端口硬件抽象层实现 (ISO C99)
 */

#include "log_port.h"
#include <string.h>

log_status_t log_port_init(log_port_t *port, const log_port_ops_t *ops)
{
    if ((port == NULL) || (ops == NULL) || (ops->write_async == NULL))
    {
        return LOG_ERR_PARAM;
    }

    memset(port, 0, sizeof(*port));
    port->ops         = *ops;
    port->initialized = true;

    return LOG_OK;
}

void log_port_deinit(log_port_t *port)
{
    if (port == NULL)
    {
        return;
    }
    memset(port, 0, sizeof(*port));
}

bool log_port_is_busy(const log_port_t *port)
{
    if ((port == NULL) || (!port->initialized))
    {
        return true;
    }
    if (port->dma_busy)
    {
        return true;
    }
    if (port->ops.is_busy != NULL)
    {
        return port->ops.is_busy(port->ops.ctx);
    }
    return false;
}

void log_port_set_dma_busy(log_port_t *port, bool busy)
{
    if ((port == NULL) || (!port->initialized))
    {
        return;
    }
    port->dma_busy = busy;
}

size_t log_port_write_blocking(log_port_t *port, const uint8_t *data, size_t len)
{
    if ((port == NULL) || (!port->initialized) || (data == NULL) || (len == 0U))
    {
        return 0U;
    }

    if (port->ops.write_blocking != NULL)
    {
        return port->ops.write_blocking(port->ops.ctx, data, len);
    }

    /* 未提供专用阻塞回调时，有限自旋轮询 write_async 兜底 */
    size_t   total = 0U;
    uint32_t spins = 0U;

    while ((total < len) && (spins < LOG_CFG_BLOCK_SPIN_LIMIT))
    {
        size_t sent = port->ops.write_async(port->ops.ctx, &data[total], len - total);
        if (sent > (len - total))
        {
            sent = len - total;
        }
        if (sent > 0U)
        {
            total += sent;
            spins = 0U;
        }
        else
        {
            spins++;
        }
    }

    return total;
}
