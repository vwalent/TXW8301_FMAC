#include "sys_config.h"
#include "typesdef.h"
#include "list.h"
#include "dev.h"
#include "devid.h"
#include "osal/string.h"
#include "osal/mutex.h"
#include "osal/semaphore.h"
#include "osal/task.h"
#include "osal/timer.h"
#include "hal/sdio_slave.h"
#include "hal/gpio.h"
#include "lib/skb/skb.h"
#include "lib/bus/macbus/mac_bus.h"
#include "lib/lmac/hgic.h"

#ifdef CUST_APP_TRANSP
/* 乒乓双缓冲状态：任一时刻至多一块处于 ARMED（挂在 DMA 上接收） */
#define SDIO_RXBUF_FREE   0   /* 空闲，可 re-arm            */
#define SDIO_RXBUF_ARMED  1   /* 已挂 DMA，正在接收当前帧   */
#define SDIO_RXBUF_FULL   2   /* 收满，等待 spi_bus_task 消费 */

struct mac_bus_sdio;

struct sdio_rxbuf {
    uint8  *data;
    struct mac_bus_sdio *bus;
    volatile uint16 len;
    volatile uint8  state;
};
#endif

struct mac_bus_sdio {
    struct mac_bus     bus;
    struct sdio_slave *dev;
    uint16 part_len;
    uint16 pkt_len;
    uint8 *rx_buf;
#ifdef CUST_APP_TRANSP
    struct os_task task;
    struct os_semaphore sema;
    struct sdio_rxbuf rxb[2];   /* rxb[0].data == rx_buf */
    uint8  busy;                /* 当前 busy 位状态 */
    uint32 busy_cnt;            /* busy 置位次数统计 */
#endif
};

#ifdef CUST_APP_TRANSP
#include "cust_app.h"

static void sdio_bus_set_busy(struct mac_bus_sdio *sdio_bus, uint32 busy);

/* 发送完成后的归还回调（在 app_tx_task 上下文执行）：
 * 把缓冲标回 FREE；若当前没有任何一块挂在 DMA 上，立即 re-arm 本块；
 * 有缓冲可用了就清 busy 让 host 恢复发送。 */
static void sdio_rxbuf_release(void *priv)
{
    struct sdio_rxbuf *rb = (struct sdio_rxbuf *)priv;
    struct mac_bus_sdio *sdio_bus = rb->bus;
    size_t psr = cpu_intrpt_save();

    rb->state = SDIO_RXBUF_FREE;
    if (sdio_bus->rxb[0].state != SDIO_RXBUF_ARMED &&
        sdio_bus->rxb[1].state != SDIO_RXBUF_ARMED) {
        rb->state = SDIO_RXBUF_ARMED;
        sdio_slave_read(sdio_bus->dev, rb->data, sdio_bus->pkt_len, FALSE);
    }
    if (sdio_bus->busy) {
        sdio_bus->busy = 0;
        sdio_bus_set_busy(sdio_bus, 0);
    }
    cpu_intrpt_restore(psr);
}

static void spi_bus_task(void *args)
{
    struct mac_bus_sdio *sdio_bus = (struct mac_bus_sdio *)args;
    int i;

    while (1) {
        os_sema_down(&sdio_bus->sema, osWaitForever);
        for (i = 0; i < 2; i++) {
            uint16 len;
            size_t psr = cpu_intrpt_save();
            if (sdio_bus->rxb[i].state != SDIO_RXBUF_FULL) {
                cpu_intrpt_restore(psr);
                continue;
            }
            len = sdio_bus->rxb[i].len;
            cpu_intrpt_restore(psr);

            if(sdio_bus->rxb[i].data[3] == HGIC_HDR_TYPE_FRM2 || sdio_bus->rxb[i].data[3] == HGIC_HDR_TYPE_FRM) {
                os_printf("cookie: %d\r\n", get_unaligned_le16(&sdio_bus->rxb[i].data[7]));
                /* 移交所有权：发送完成后由 app_tx_task 调 sdio_rxbuf_release 归还 */
                if (app_tx_submit(sdio_bus->rxb[i].data + 22, len - 22,
                                sdio_rxbuf_release, &sdio_bus->rxb[i])) {
                    /* 队列满：丢这一帧，立刻回收缓冲 */
                    sdio_rxbuf_release(&sdio_bus->rxb[i]);
                }
            } else {
                /* 非透传模式：直接交给 mac bus recv 回调处理 */
                sdio_bus->bus.recv(&sdio_bus->bus, sdio_bus->rxb[i].data, len);
            }
        }
    }
}
#endif

static void sdio_bus_set_busy(struct mac_bus_sdio *sdio_bus, uint32 busy)
{
    //gpio_set_val(PA_8, busy);
    sdio_slave_ioctl(sdio_bus->dev, SDIO_SLAVE_IO_CMD_SET_USER_REG1, busy);
}

static int32 sdio_bus_write(struct mac_bus *bus, uint8 *buff, int32 len)
{
    int32 ret = RET_OK;
    struct mac_bus_sdio *sdio_bus = container_of(bus, struct mac_bus_sdio, bus);

    ret = sdio_slave_write(sdio_bus->dev, buff, ALIGN(len, 4), TRUE);
    if (ret) {
        sdio_bus->bus.txerr++;
    }
    return ret;
}

static int32 sdio_bus_write_scatter(struct mac_bus *bus, scatter_data *data, int count)
{
    int32 ret = RET_OK;
    struct mac_bus_sdio *sdio_bus = container_of(bus, struct mac_bus_sdio, bus);

    ret = sdio_slave_write_scatter(sdio_bus->dev, data, count, TRUE);
    if (ret) {
        sdio_bus->bus.txerr++;
    }
    return ret;
}

static void sdio_bus_irq(uint32 irq, uint32 param1, uint32 param2, uint32 param3)
{
    struct mac_bus_sdio *sdio_bus = (struct mac_bus_sdio *)param1;
#ifdef SDIO_PART_TRANS
    struct hgic_hdr *hdr = (struct hgic_hdr *)sdio_bus->rx_buf;
#endif
#ifndef CUST_APP_TRANSP
    int32  ret = 0;
#endif
    //gpio_set_val(1, 1);
    switch (irq) {
        case SDIO_SLAVE_IRQ_RX:
#ifdef SDIO_PART_TRANS
            if (sdio_bus->part_len == 0 && hdr->magic == HGIC_HDR_TX_MAGIC && param3 < hdr->length) {
                sdio_bus->part_len = param3;
                break;
            }
            if (sdio_bus->part_len > 0) { param3 += sdio_bus->part_len; }
            sdio_bus->part_len = 0;
#endif
#ifdef CUST_APP_TRANSP
            {
                int cur, other;
                size_t psr = cpu_intrpt_save();
                /* DMA 刚收满的必然是当前 ARMED 的那块 */
                cur = (sdio_bus->rxb[0].state == SDIO_RXBUF_ARMED) ? 0 : 1;
                sdio_bus->rxb[cur].len   = (uint16)param3;
                sdio_bus->rxb[cur].state = SDIO_RXBUF_FULL;
                other = cur ^ 1;
                if (sdio_bus->rxb[other].state == SDIO_RXBUF_FREE) {
                    /* 乒乓：立刻把另一块挂给 DMA，host 可背靠背推帧，
                     * 已收满的这块在消费期间绝不被覆盖 */
                    sdio_bus->rxb[other].state = SDIO_RXBUF_ARMED;
                    sdio_slave_read(sdio_bus->dev, sdio_bus->rxb[other].data, sdio_bus->pkt_len, FALSE);
                } else {
                    /* 两块都占满：没有缓冲可挂，置 busy 顶回 host */
                    sdio_bus->busy = 1;
                    sdio_bus_set_busy(sdio_bus, 1);
                    sdio_bus->busy_cnt++;
                }
                cpu_intrpt_restore(psr);
                os_sema_up(&sdio_bus->sema);
            }
#else
            ret = sdio_bus->bus.recv(&sdio_bus->bus, sdio_bus->rx_buf, param3);
            if (ret) {
                if (ret == -ENOMEM) {
                    sdio_bus_set_busy(sdio_bus, 1);
                }
                sdio_bus->bus.rxerr++;
            } else {
                ret = skbpool_freesize(1) < sdio_bus->pkt_len;
                sdio_bus_set_busy(sdio_bus, ret);
            }
            sdio_slave_read(sdio_bus->dev, sdio_bus->rx_buf, sdio_bus->pkt_len, FALSE);
#endif
            break;
        case SDIO_SLAVE_IRQ_RESET:
#ifdef CUST_APP_TRANSP
            {
                /* host 复位：状态全部清空，重新从 rxb[0] 开始挂。
                 * 注：若队列里还有待发帧引用 rxb[]，其 release 只会把
                 * 状态标回 FREE，不会破坏这里的 ARMED 不变式。 */
                size_t psr = cpu_intrpt_save();
                sdio_bus->rxb[0].state = SDIO_RXBUF_FREE;
                sdio_bus->rxb[1].state = SDIO_RXBUF_FREE;
                sdio_bus->rxb[0].state = SDIO_RXBUF_ARMED;
                sdio_slave_read(sdio_bus->dev, sdio_bus->rxb[0].data, sdio_bus->pkt_len, FALSE);
                cpu_intrpt_restore(psr);
            }
#else
            sdio_slave_read(sdio_bus->dev, sdio_bus->rx_buf, sdio_bus->pkt_len, FALSE);
#endif
            //gpio_set_dir(PC_1, GPIO_DIR_OUTPUT);
            //gpio_set_dir(PC_2, GPIO_DIR_OUTPUT);
            //gpio_set_dir(PA_8, GPIO_DIR_OUTPUT);
            break;
        default:
            break;
    }
    //gpio_set_val(1, 0);
}

static int32 sdio_bus_ioctl(struct mac_bus *bus, uint32 cmd, uint32 param1, uint32 param2)
{
    int32 ret = -ENOTSUPP;
    struct mac_bus_sdio *sdio_bus = container_of(bus, struct mac_bus_sdio, bus);
    switch (cmd) {
        case MACBUS_IOCTL_BUFFER_IDLE:
            sdio_bus_set_busy(sdio_bus, 0);
        default:
            break;
    }
    return ret;
}

__init struct mac_bus *mac_bus_sdio_attach(mac_bus_recv recv, void *priv, uint16 drv_aggsize)
{
    int32  ret = RET_OK;
    struct mac_bus_sdio *sdio_bus;
    struct sdio_slave *sdio = (struct sdio_slave *)dev_get(HG_SDIOSLAVE_DEVID);

    if (sdio == NULL) {
        return NULL;
    }

    sdio_bus = os_zalloc(sizeof(struct mac_bus_sdio));
    ASSERT(sdio_bus && recv);
    sdio_bus->bus.write = sdio_bus_write;
#ifdef DMA_SCATTER_COUNT
    sdio_bus->bus.write_scatter = sdio_bus_write_scatter;
#endif
    sdio_bus->bus.ioctl = sdio_bus_ioctl;
    sdio_bus->bus.type  = MAC_BUS_TYPE_SDIO;
    sdio_bus->bus.recv  = recv;
    sdio_bus->bus.priv  = priv;
    sdio_bus->dev       = sdio;
    sdio_bus->pkt_len   = drv_aggsize > 2048 ? drv_aggsize : 2048;
    sdio_bus->rx_buf    = os_malloc(sdio_bus->pkt_len);
    ASSERT(sdio_bus->rx_buf);
#ifdef CUST_APP_TRANSP
    /* 乒乓第二块缓冲；rxb[0] 复用 rx_buf（下面首个 sdio_slave_read 挂的是它） */
    sdio_bus->rxb[0].data  = sdio_bus->rx_buf;
    sdio_bus->rxb[1].data  = os_malloc(sdio_bus->pkt_len);
    ASSERT(sdio_bus->rxb[1].data);
    sdio_bus->rxb[0].bus   = sdio_bus;
    sdio_bus->rxb[1].bus   = sdio_bus;
    sdio_bus->rxb[0].state = SDIO_RXBUF_ARMED;
    sdio_bus->rxb[1].state = SDIO_RXBUF_FREE;
    sdio_bus->busy         = 0;
    sdio_bus->busy_cnt     = 0;
    os_sema_init(&sdio_bus->sema, 0);
    OS_TASK_INIT("spi_bus", &sdio_bus->task, spi_bus_task, sdio_bus, OS_TASK_PRIORITY_NORMAL, 512);
#endif
    ret = sdio_slave_open(sdio_bus->dev, SDIO_SLAVE_SPEED_48M, 0); //SDIO_SLAVE_SPEED_4M
    sdio_slave_read(sdio_bus->dev, sdio_bus->rx_buf, sdio_bus->pkt_len, FALSE);
    sdio_slave_request_irq(sdio_bus->dev, sdio_bus_irq, (uint32)sdio_bus);
    os_printf("SDIO bus init done, ret = %d\r\n", ret);
    //gpio_set_dir(PC_1, GPIO_DIR_OUTPUT);
    //gpio_set_dir(PC_2, GPIO_DIR_OUTPUT);
    //gpio_set_dir(PA_8, GPIO_DIR_OUTPUT);
    return &sdio_bus->bus;
}

void mac_bus_sdio_detach(struct mac_bus *bus)
{
    struct sdio_slave *sdio = (struct sdio_slave *)dev_get(HG_SDIOSLAVE_DEVID);
    if (sdio) {
        sdio_slave_close(sdio);
    }
}

