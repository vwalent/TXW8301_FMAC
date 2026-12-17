// @file    uart_bus.c
// @author
// @brief

// Revision History
// V1.0.0  06/28/2019  First Release
// V1.0.1  08/06/2019  use uart1 when 40pin
// V1.0.2  10/28/2019  modify uart_bus_irq_hdl

#include "tx_platform.h"
#include "typesdef.h"
#include "list.h"
#include "dev.h"
#include "devid.h"
#include "osal/string.h"
#include "osal/mutex.h"
#include "osal/semaphore.h"
#include "osal/mutex.h"
#include "osal/task.h"
#include "osal/timer.h"
#include "osal/work.h"
#include "hal/uart.h"
#include "hal/gpio.h"
#include "hal/timer_device.h"
#include "hal/dma.h"
#include "lib/skb/skb.h"
#include "lib/lmac/hgic.h"
#include "lib/bus/macbus/mac_bus.h"
#include "lib/common/rbuffer.h"
#include "lib/misc/drivercmd.h"
#include "lib/common/ticker_api.h"
#include "lib/syscfg/syscfg.h"
#include "lib/lmac/hgic.h"
#include "lib/net/utils.h"
#include "lib/umac/wifi_mgr.h"

#ifdef CUST_UART_ETH
#include "cust_app.h"
#endif
#include "syscfg.h"

#define UART_BUS_RX_BUF_SIZE (4096)
#ifdef CUST_UART_ETH
#define UART_BUFF_OFFSET (14) // 14 bytes for ether header
#else
#define UART_BUFF_OFFSET (0)
#endif

struct mac_bus_uart {
    struct mac_bus bus;
    struct uart_device *uart;
    struct os_task task;
    struct os_semaphore sema;
    struct os_mutex lock;
    struct dma_device *dma;
    struct timer_device *timer;
    uint8  rxbuff[UART_BUS_RX_BUF_SIZE];
    RBUFFER_DEF_R(rb, uint8);
    uint32 rxcount;
    uint32 stop_pos;
    uint16 magic;
    uint16 frm_len;
    uint16 fixlen;
    uint8  rx_chn;
    struct wifimgr_submod smod;
};

#ifdef MACBUS_UART

#ifdef CUST_APP_TRANSP
#include "cust_app.h"
#endif

#ifdef CUST_UART_TRANSP

#include "lwip/sockets.h"
#include "lib/atcmd/libatcmd.h"

enum uart_p2p_protol {
    UART_P2P_NOR = 0,
    UART_P2P_TCP = 1,
    UART_P2P_UDP = 2,
    UART_P2P_MAX,
};

struct uart_p2p_config {
    enum uart_p2p_protol protol;
    struct sockaddr_in target_addr;
    int socket_fd;
};

struct uart_p2p_config uart_p2p_cfg = {
    .protol = UART_P2P_NOR,
    .target_addr = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = 0,
        .sin_port = 0,
    },
    .socket_fd = -1,
};

void uart_bus_socket_init(struct uart_p2p_config * sys_up2p_cfg, uint16 protol, in_addr_t ta_addr, in_port_t ta_port)
{
    // Initialize the socket for TCP or UDP communication
    if (sys_up2p_cfg->protol != protol || \
        sys_up2p_cfg->target_addr.sin_addr.s_addr != ta_addr || \
        sys_up2p_cfg->target_addr.sin_port != ta_port) {
            if (sys_up2p_cfg->socket_fd >= 0) {
                close(sys_up2p_cfg->socket_fd);
                sys_up2p_cfg->socket_fd = -1;
                os_printf("Change the protol to %d, close the old socket\r\n", uart_p2p_protol);
            }
            sys_up2p_cfg->protol = protol;
            sys_up2p_cfg->target_addr.sin_addr.s_addr = ta_addr;
            sys_up2p_cfg->target_addr.sin_port = ta_port;
    }

    if (protol == UART_P2P_NOR) {
        // No socket needed for normal UART operation
        os_printf("UART_P2P is in normal mode, no socket created\r\n");
    } else if (protol == UART_P2P_TCP) {
        sys_up2p_cfg->socket_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (sys_up2p_cfg->socket_fd < 0) {
            os_printf("TCP socket creation failed\r\n");
        }
        if (connect(sys_up2p_cfg->socket_fd, (struct sockaddr *)&sys_up2p_cfg->target_addr, sizeof(sys_up2p_cfg->target_addr)) < 0) {
            os_printf("TCP connect failed\r\n");
            close(sys_up2p_cfg->socket_fd);
            sys_up2p_cfg->socket_fd = -1;
        }
    } else if (protol == UART_P2P_UDP) {
        sys_up2p_cfg->socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (sys_up2p_cfg->socket_fd < 0) {
            os_printf("UDP socket creation failed\r\n");
        }
    } else  {
        os_printf("Invalid protol specified\r\n");
    }
}

int32 sys_atcmd_uart_p2p(const char *cmd, char *argv[], uint32 argc)
{
    if (argc == 1 && argv[0][0] == '?') {
        if (uart_p2p_cfg.protol != UART_P2P_NOR) {
            atcmd_printf("%s,target ip addr:%s,port:%d\r\n", uart_p2p_cfg.protol == UART_P2P_TCP ? "TCP" : "UDP", inet_ntoa(uart_p2p_cfg.target_addr.sin_addr.s_addr), uart_p2p_cfg.target_addr.sin_port);
        } else {
            atcmd_printf("UART_P2P is in normal mode\r\n");
        }
        atcmd_ok;
    } else if (argc == 3) {
        if (os_atoi(argv[0]) < UART_P2P_MAX) {
            uart_bus_socket_init(&uart_p2p_cfg, os_atoi(argv[0]), inet_addr(argv[1]), htons(os_atoi(argv[2])));
            atcmd_ok;
        } else {
            atcmd_err("Invalid protol. Usage: AT+UART_P2P=<protol:0|NOR,1|TCP,2|UDP>,<ip>,<port> / AT+UART_P2P=?\r\n");
        }
    } else if(argv[0][0] == UART_P2P_NOR) {
        uart_bus_socket_init(&uart_p2p_cfg, UART_P2P_NOR, 0, 0);
        atcmd_ok;
    } else {
        atcmd_err("Invalid arguments. Usage: AT+UART_P2P=<protol:0|NOR,1|TCP,2|UDP>,<ip>,<port> / AT+UART_P2P=?\r\n");
    }
    return 0;
}
#endif

static void uart_bus_task(void *args)
{
    int32  count;
    int32  part;
    uint8 *buf;
    struct mac_bus_uart *uart_bus = (struct mac_bus_uart *)args;

    while (1) {
        os_sema_down(&uart_bus->sema, osWaitForever);
        count = (uart_bus->stop_pos >= uart_bus->rb.rpos) ?
                (uart_bus->stop_pos - uart_bus->rb.rpos) :
                (uart_bus->rb.qsize - uart_bus->rb.rpos + uart_bus->stop_pos);
        if (count > 0) {
            int32 datalen = count;                          /* 环里真正的数据字节数 */
            int32 framelen = datalen + UART_BUFF_OFFSET;    /* 整帧 = 14B 以太头 + 数据 */
            buf = os_malloc(framelen);
#ifdef CUST_UART_ETH
            ether_packet(buf, UART_BUFF_OFFSET);
#endif
            if (buf) {
                if (uart_bus->stop_pos > uart_bus->rb.rpos) {
                    hw_memcpy(buf + UART_BUFF_OFFSET, uart_bus->rxbuff + uart_bus->rb.rpos, datalen);
                } else {
                    part = uart_bus->rb.qsize - uart_bus->rb.rpos;
                    hw_memcpy(buf + UART_BUFF_OFFSET, uart_bus->rxbuff + uart_bus->rb.rpos, part);
                    hw_memcpy(buf + UART_BUFF_OFFSET + part, uart_bus->rxbuff, uart_bus->stop_pos);
                }
#ifdef CUST_APP_TRANSP
                if (sys_status.dhcpc_done == 1 && app_cfg.protocal != APP_PROTOCAL_NOR && app_cfg.socket_fd >= 0) {
                    /* 移交所有权给 app_tx 队列：发送与 os_free 由 app_tx_task 完成。
                     * 队列满返回非 0，buf 未移交，走下面本地 os_free 丢帧。 */
                    if (app_tx_submit(buf, framelen, os_free, NULL) == 0) {
                        buf = NULL;
                    }
                } else {
                    uart_bus->bus.recv(&uart_bus->bus, buf, framelen);
                }
#else
                uart_bus->bus.recv(&uart_bus->bus, buf, framelen);
#endif
                if (buf) {
                    os_free(buf);
                }
            }
            uart_bus->rb.rpos = RB_NPOS(&uart_bus->rb, rpos, datalen);
        }
    }
}

static void uart_bus_timer_cb(uint32 args, uint32 flags)
{
    struct mac_bus_uart *uart_bus = (struct mac_bus_uart *)args;
    uart_bus->stop_pos = uart_bus->rb.wpos;
    uart_bus->rxcount = 0;
    uart_bus->frm_len = 0;
    uart_bus->magic   = 0;
    os_sema_up(&uart_bus->sema);
}

static int32 uart_bus_irq_hdl(uint32 irq_flag, uint32 irq_data, uint32 param1, uint32 param2)
{
    struct mac_bus_uart *uart_bus = (struct mac_bus_uart *)irq_data;

    switch (irq_flag) {
        case UART_IRQ_FLAG_RX_BYTE:
            if (uart_bus->fixlen > 0) {
                uart_bus->bus.recv(&uart_bus->bus, uart_bus->rxbuff, uart_bus->fixlen);
                uart_bus->rx_chn = uart_gets(uart_bus->uart, uart_bus->rxbuff, uart_bus->fixlen);
            } else {
                timer_device_stop(uart_bus->timer);
                RB_SET(&uart_bus->rb, (uint8)param1);
                uart_bus->rxcount++;
                if (uart_bus->rxcount <= 2) {
                    uart_bus->magic >>= 8;
                    uart_bus->magic |= (uint8)param1 << 8;
                } else if (uart_bus->rxcount == 5 || uart_bus->rxcount == 6) {
                    uart_bus->frm_len >>= 8;
                    uart_bus->frm_len |= (uint8)param1 << 8;
                }

                if ((uart_bus->magic == 0x1A2B && uart_bus->frm_len && uart_bus->rxcount >= uart_bus->frm_len) ||
                    (RB_COUNT(&uart_bus->rb) >= UART_BUS_RX_BUF_SIZE - 1)) {
                    uart_bus->stop_pos = uart_bus->rb.wpos;
                    uart_bus->rxcount = 0;
                    uart_bus->frm_len = 0;
                    uart_bus->magic   = 0;
                    os_sema_up(&uart_bus->sema);
                }
                timer_device_start(uart_bus->timer, 5000, uart_bus_timer_cb, (uint32)uart_bus);
            }
            break;
        default:
            break;
    }
    return 0;
}

static int uart_bus_write(struct mac_bus *bus, uint8 *buff, int len)
{
    struct mac_bus_uart *uart_bus = container_of(bus, struct mac_bus_uart, bus);
    ASSERT(uart_bus->uart);
    os_mutex_lock(&uart_bus->lock, osWaitForever);
    uart_puts(uart_bus->uart, buff + UART_BUFF_OFFSET, len - UART_BUFF_OFFSET);
    delay_us(10*24*1000000/UARTBUS_DEV_BAUDRATE); // 24Bytes
    os_mutex_unlock(&uart_bus->lock);
    return RET_OK;
}

static int32 uart_device_init(struct mac_bus_uart *uart_bus)
{
    uart_close(uart_bus->uart);
    delay_us(100); // very important!
    uart_open(uart_bus->uart, UARTBUS_DEV_BAUDRATE);
    dma_stop(uart_bus->dma, uart_bus->rx_chn);
    if (uart_bus->fixlen > 0) {
        uart_bus->rx_chn = uart_gets(uart_bus->uart, uart_bus->rxbuff, uart_bus->fixlen);
    }
    uart_request_irq(uart_bus->uart, uart_bus_irq_hdl, UART_IRQ_FLAG_RX_BYTE, (uint32)uart_bus); // request irq at last
    return RET_OK;
}

static int32 uart_bus_set_fixlen(struct mac_bus_uart *uart_bus, uint16 fixlen)
{
    if (uart_bus->fixlen != fixlen) {
        sys_cfgs.uart_fixlen = fixlen;
        syscfg_save();
        uart_bus->fixlen = fixlen; // change fixlen after write flash
        uart_device_init(uart_bus);
    }
    os_printf("uart bus fixlen set %d\r\n", uart_bus->fixlen);
    return RET_OK;
}

static int32 uart_bus_proc_cmd(struct wifimgr_submod *smod, struct sk_buff **skb)
{
    int32 ret = -ENOTSUPP;
    uint8 *data = NULL;
    uint32 cmd_id = 0;
    struct sk_buff *nskb;
    struct hgic_ctrl_hdr *ctrl = (struct hgic_ctrl_hdr *)((*skb)->data);
    struct mac_bus_uart *uart_bus = container_of(smod, struct mac_bus_uart, smod);

    cmd_id  = HDR_CMDID(ctrl);
    data    = (uint8 *)(ctrl + 1);
    switch (cmd_id) {
        case HGIC_CMD_SET_UART_FIXLEN:
            ret = uart_bus_set_fixlen(uart_bus, get_unaligned_le16(data));
            break;
        case HGIC_CMD_GET_UART_FIXLEN:
            nskb = wifi_mgr_alloc_resp(*skb, (int8 *)&uart_bus->fixlen, 2);
            if (nskb) {
                kfree_skb(*skb);
                *skb = nskb;
                ret = 2;
            } else {
                ret = -ENOMEM;
            }
            break;
        default:
            break;
    }
    return ret;
}
static int uart_bus_ioctl(struct mac_bus *bus, uint32 cmd, uint32 param1, uint32 param2)
{
    return -ENOTSUPP;
}


/**
 * @brief UART mac bus initialization
 *
 * @param recv  Mac bus recv function
 * @param priv  UART mac bus
 * @return __init
 *
 */
__init struct mac_bus *mac_bus_uart_attach(mac_bus_recv recv, void *priv, uint16 drv_aggsize)
{
    struct mac_bus_uart *uart_bus = NULL;
    int32 ret;

    uart_bus = os_zalloc(sizeof(struct mac_bus_uart));
    ASSERT(uart_bus && recv);
    uart_bus->bus.write = uart_bus_write;
    uart_bus->bus.ioctl = uart_bus_ioctl;
    uart_bus->bus.type  = MAC_BUS_TYPE_UART;
    uart_bus->bus.recv  = recv;
    uart_bus->bus.priv  = priv;
#if MACBUS_UART_FIXLEN
    uart_bus->fixlen    = MACBUS_UART_FIXLEN;
#else
    uart_bus->fixlen    = (sys_cfgs.uart_fixlen > UART_BUS_RX_BUF_SIZE) ? UART_BUS_RX_BUF_SIZE : sys_cfgs.uart_fixlen;
#endif
    RB_INIT_R(&uart_bus->rb, UART_BUS_RX_BUF_SIZE, uart_bus->rxbuff);
    os_printf("uart bus fixlen=%d\r\n", uart_bus->fixlen);
    uart_bus->timer = (struct timer_device *)dev_get(UART_BUS_TIMER);
    ASSERT(uart_bus->timer);
    timer_device_open(uart_bus->timer, TIMER_TYPE_ONCE, 0);
    uart_bus->uart = (struct uart_device *)dev_get(UARTBUS_DEV);
    ASSERT(uart_bus->uart);
    uart_bus->dma = (struct dma_device *)dev_get(HG_DMAC_DEVID);
    ASSERT(uart_bus->dma);
    uart_ioctl(uart_bus->uart, UART_IOCTL_CMD_USE_DMA, (uint32)uart_bus->dma, 0);
    os_sema_init(&uart_bus->sema, 0);
    os_mutex_init(&uart_bus->lock);
    OS_TASK_INIT("uart_bus", &uart_bus->task, uart_bus_task, uart_bus, OS_TASK_PRIORITY_NORMAL, 512);
    ret = uart_device_init(uart_bus);
    ASSERT(!ret);
    uart_bus->smod.name     = "uart";
    uart_bus->smod.type     = WIFI_MGR_STYPE_NONE;
    uart_bus->smod.cmd_proc = uart_bus_proc_cmd;
    wifi_mgr_add_submod(&uart_bus->smod);
    return &uart_bus->bus;
}
#endif

