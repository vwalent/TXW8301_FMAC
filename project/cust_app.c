#include "cust_app.h"
#include "osal/msgqueue.h"
#include "osal/semaphore.h"
#include "osal/task.h"
#include "osal/mutex.h"
#include "osal/sleep.h"
#include "dev.h"
#include "devid.h"
#include "errno.h"
#include "hal/sdio_slave.h"
#include "lib/lmac/hgic.h"      /* HGIC_HDR_RX_MAGIC / HGIC_HDR_TYPE_FRM2，放在 cust_app.h(含 osal/string.h) 之后 */
#include "lib/umac/wifi_mgr.h"

struct app_config app_cfg = {
    .protocal = APP_PROTOCAL_NOR,
    .target_addr = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = 0,
        .sin_port = 0,
    },
    .socket_fd = -1,
};

#ifdef CUST_UART_ETH
struct cust_uart_eth_config uart_eth_cfg = {
    .des_addr = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
    .src_addr = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
};
#endif

void app_send(void *buf, size_t count)
{
    //sys_cfgs.dhcpc_en == 0 && sys_status.dhcpc_done == 1 &&
    if(app_cfg.socket_fd >= 0) {
        send(app_cfg.socket_fd, buf, count, 0);
    } else {
        os_printf("CUSTAPP send data failed, dhcpc not done\r\n");
        return;
    }
}

/************************ app_tx 发送队列 ************************
 * 透传模式下，总线接收任务（uart_bus_task / spi_bus_task）只负责
 * 把帧移交给本队列，真正的阻塞 send 由 app_tx_task 完成：
 *   - TCP 背压（snd_buf 满）只压在队列上，不会卡死总线任务；
 *   - 队列满时 submit 失败，由调用方按丢帧处理；
 *   - socket_fd 的 check-and-use 与 app_socket_init 的 close
 *     由 app_fd_lock 串行化，消除 use-after-free 竞态。
 ****************************************************************/

struct app_tx_item {
    uint8          *buf;
    uint32          len;
    app_tx_release  release;
    void           *priv;
};

static struct os_msgqueue  app_tx_q;
static struct os_task      app_tx_task_obj;
static struct os_mutex     app_fd_lock;
static struct app_tx_item  app_tx_items[APP_TX_QUEUE_DEPTH];
static volatile uint32     app_tx_used_map;   /* bit i = 1: items[i] 在队列中 */
static volatile uint8      app_tx_inited;

volatile uint32 app_tx_ok_cnt;
volatile uint32 app_tx_drop_cnt;
volatile uint32 app_tx_q_wm;
volatile uint32 app_tx_drop_nofd;    /* 无连接时丢帧 */
volatile uint32 app_tx_drop_send;    /* send() 失败丢帧（连接半死/对端异常） */
volatile uint32 app_tx_drop_full;    /* 队列满丢帧（TCP 背压） */
extern struct wifi_mgr *g_wifimgr;

static void app_tx_task_func(void *arg);

static void app_tx_init_once(void)
{
    size_t psr = cpu_intrpt_save();
    if (app_tx_inited) {
        cpu_intrpt_restore(psr);
        return;
    }
    app_tx_inited = 1;
    cpu_intrpt_restore(psr);

    os_msgq_init(&app_tx_q, APP_TX_QUEUE_DEPTH);
    os_mutex_init(&app_fd_lock);
    OS_TASK_INIT("app_tx", &app_tx_task_obj, app_tx_task_func, 0, OS_TASK_PRIORITY_NORMAL, 512);
}

/************************ app_rx 上行通道（空口 → 总线） ************************
 * 远端经空口来的数据由 lwIP 投递到 app socket，本任务把它收出来，
 * 按与下行完全对称的帧格式自己拼头后直接调 sdio_slave_write 写给 host：
 *   buf = hgic_hdr(8B: magic 0x2B1A / type FRM2 / length=len+22 / cookie)
 *       + eth(14B: dest=FF*6, src=本机MAC, type=0x0800)
 *       + payload（socket recv 出来的数据）
 * （下行是 host 发 hgic_hdr(0x1A2B)+eth+payload，spi_bus_task 剥 22B 喂 socket）
 *
 * sdio_slave_write(sync=TRUE) 语义（hgsdio20 驱动反汇编确认）：
 *   kick DMA + USER_REG0=(blk_len<<8)|1，中断脚由 slave 硬件自动拉低通知 host；
 *   阻塞直到 host 把数据读走才返回 0；host 2 秒不来读会打印
 *   "sdio dev tx timeout, need reset device!" 并复位 SDIO 控制器。
 *
 * 注意：
 *  - recv 用 MSG_DONTWAIT 轮询且在 app_fd_lock 保护下进行，与
 *    app_socket_init 的 close 互斥，避免阻塞 recv 期间 socket 被关闭
 *    造成 use-after-free / 死锁；
 *  - sdio_slave_write 内部有 tx_lock，与 wifi_mgr 的 AT 响应等其它上行互斥；
 *  - buf 一次性 os_malloc 终身复用（同 sdio rx_buf 模式）。
 ****************************************************************/
#define APP_RX_HDR_LEN   22           /* 8B HGIC + 14B ETH，与下行对称 */
#define APP_RX_BUF_SIZE  1600         /* 22B 头 + 最大 1560B payload */
#define APP_RX_ETH_TYPE  0x0800       /* IPv4；host 工具一般只看 payload */

static struct os_task  app_rx_task_obj;
static volatile uint8  app_rx_inited;
static uint8          *app_rx_buf;

volatile uint32 app_rx_ok_cnt;        /* 上行成功帧数 */
volatile uint32 app_rx_drop_cnt;      /* 上行失败帧数（sdio write 失败） */
volatile uint32 app_rx_err_cnt;       /* recv 对端关闭计数 */

static void app_rx_task_func(void *arg)
{
    int32 len;
    int32 ret;
    int32 rerr = 0;
    int32 cur_fd;
    int32 last_fd = -2;
    uint32 rerr_wm = 0;
    uint8 *eth;
    // struct hgic_hdr *hdr;
    struct sdio_slave *sdio = NULL;
    static uint16 rx_cookie;

    app_rx_buf = os_malloc(APP_RX_BUF_SIZE);
    ASSERT(app_rx_buf);

    while (1) {
        /* 未建链：等 AT+CUSTAPP 配置 */
        if (app_cfg.socket_fd < 0) {
            if (last_fd != -1) {
                last_fd = -1;
                os_printf("app_rx: no socket, wait AT+CUSTAPP\r\n");
            }
            os_sleep_ms(200);
            continue;
        }

        if (sdio == NULL) {
            sdio = (struct sdio_slave *)dev_get(HG_SDIOSLAVE_DEVID);
            if (sdio == NULL) {
                os_sleep_ms(200);
                continue;
            }
        }

        os_mutex_lock(&app_fd_lock, osWaitForever);
        cur_fd = app_cfg.socket_fd;
        if (cur_fd >= 0) {
            len = recv(cur_fd, app_rx_buf + APP_RX_HDR_LEN,
                       APP_RX_BUF_SIZE - APP_RX_HDR_LEN, MSG_DONTWAIT);
            rerr = (len < 0) ? errno : 0;
        } else {
            len = -1;
            rerr = EAGAIN;
        }
        os_mutex_unlock(&app_fd_lock);

        if (cur_fd != last_fd) {
            os_printf("app_rx: polling fd=%d\r\n", (int)cur_fd);
            last_fd = cur_fd;
            rerr_wm = 0;
        }

        if (len > 0) {
            /* 8B HGIC 头（小端）：与 host 下行帧格式对称 */
            // hdr = (struct hgic_hdr *)app_rx_buf;
            // hdr->magic  = HGIC_HDR_RX_MAGIC;      /* 0x2B1A */
            // hdr->type   = HGIC_HDR_TYPE_FRM2;     /* 9 = 数据帧 */
            // hdr->ifidx  = 1;
            // hdr->flags  = 0;
            // hdr->length = len + APP_RX_HDR_LEN;
            // hdr->cookie = rx_cookie++;
            // 留出hdr头部8B空间,会在wifi_mgr_buswrite_data中填充

            /* 14B 以太头 */
            eth = app_rx_buf + 8;
            os_memset(eth, 0xFF, 6);                    /* dest：广播，host 侧不关心 */
            os_memcpy(eth + 6, sys_cfgs.mac, 6);        /* src：本机 MAC */
            eth[12] = (APP_RX_ETH_TYPE >> 8) & 0xFF;
            eth[13] = APP_RX_ETH_TYPE & 0xFF;

            // ret = sdio_slave_write(sdio, app_rx_buf, ALIGN(len + APP_RX_HDR_LEN, 4), TRUE);
            ret = wifi_mgr_buswrite_data(g_wifimgr, app_rx_buf, ALIGN(len + APP_RX_HDR_LEN, 4), 0);
            if (ret == 0) {
                app_rx_ok_cnt++;
                os_printf("app_rx: sdio write ok, len=%d, cookie=%d\r\n", (int)(len + APP_RX_HDR_LEN), (int)((rx_cookie - 1) & 0xFFFF));
            } else {
                app_rx_drop_cnt++;
                os_printf("app_rx: sdio write fail %d\r\n", (int)ret);
            }
        } else if (len == 0) {
            app_rx_err_cnt++;          /* TCP 对端已关闭，降速轮询 */
            if (rerr_wm < 3) {
                rerr_wm++;
                os_printf("app_rx: peer closed fd=%d\r\n", (int)cur_fd);
            }
            os_sleep_ms(100);
        } else {
            /* -1：EAGAIN=无数据正常节拍；其它 errno 说明连接已坏，必须暴露出来 */
            if (rerr != EAGAIN && rerr_wm < 8) {
                rerr_wm++;
                os_printf("app_rx: recv errno=%d on fd=%d (conn broken?)\r\n",
                          (int)rerr, (int)cur_fd);
            }
            os_sleep_ms(5);
        }
    }
}

static void app_rx_init_once(void)
{
    size_t psr = cpu_intrpt_save();
    if (app_rx_inited) {
        cpu_intrpt_restore(psr);
        return;
    }
    app_rx_inited = 1;
    cpu_intrpt_restore(psr);
    OS_TASK_INIT("app_rx", &app_rx_task_obj, app_rx_task_func, 0, OS_TASK_PRIORITY_NORMAL, 512);
}

int32 app_tx_submit(uint8 *buf, uint32 len, app_tx_release release, void *priv)
{
    int i;
    int32 cnt;
    size_t psr;
    struct app_tx_item *it;

    app_tx_init_once();

    /* 池槽位 == 队列深度，拿到空槽即意味着队列放得下 */
    psr = cpu_intrpt_save();
    for (i = 0; i < APP_TX_QUEUE_DEPTH; i++) {
        if (!(app_tx_used_map & BIT(i))) {
            app_tx_used_map |= BIT(i);
            break;
        }
    }
    cpu_intrpt_restore(psr);
    if (i >= APP_TX_QUEUE_DEPTH) {
        app_tx_drop_cnt++;
        app_tx_drop_full++;
        return -1;
    }

    it = &app_tx_items[i];
    it->buf     = buf;
    it->len     = len;
    it->release = release;
    it->priv    = priv;

    if (os_msgq_put(&app_tx_q, (uint32)it, 0)) {
        psr = cpu_intrpt_save();
        app_tx_used_map &= ~BIT(i);
        cpu_intrpt_restore(psr);
        app_tx_drop_cnt++;
        app_tx_drop_full++;
        return -1;
    }

    cnt = os_msgq_cnt(&app_tx_q);
    if (cnt > (int32)app_tx_q_wm) {
        app_tx_q_wm = cnt;
    }
    return 0;
}

static void app_tx_task_func(void *arg)
{
    struct app_tx_item *it;
    int32 ret;
    size_t psr;

    while (1) {
        it = (struct app_tx_item *)os_msgq_get(&app_tx_q, osWaitForever);
        if (it == NULL) {
            continue;
        }

        os_mutex_lock(&app_fd_lock, osWaitForever);
        if (app_cfg.socket_fd >= 0) {
            ret = send(app_cfg.socket_fd, it->buf, it->len, 0);
            if (ret == (int32)it->len) {
                app_tx_ok_cnt++;
            } else {
                app_tx_drop_cnt++;
                app_tx_drop_send++;
            }
        } else {
            app_tx_drop_cnt++;   /* 无连接，直接丢 */
            app_tx_drop_nofd++;
        }
        os_mutex_unlock(&app_fd_lock);

        /* 归还缓冲：UART = os_free，SDIO = re-arm 挂回 DMA */
        if (it->release) {
            it->release(it->priv);
        }

        psr = cpu_intrpt_save();
        app_tx_used_map &= ~BIT((int)(it - app_tx_items));
        cpu_intrpt_restore(psr);
    }
}

/* Initialize the socket for TCP or UDP communication */
void app_socket_init(struct app_config * custapp_cfg, uint16 protocal, in_addr_t ta_addr, in_port_t ta_port)
{
    /* close/重建 与 app_tx_task/app_rx_task 里的 send/recv 互斥，避免 use-after-free */
    app_tx_init_once();
    app_rx_init_once();
    os_mutex_lock(&app_fd_lock, osWaitForever);

    // Initialize the socket for TCP or UDP communication
    if (custapp_cfg->protocal != protocal || \
        custapp_cfg->target_addr.sin_addr.s_addr != ta_addr || \
        custapp_cfg->target_addr.sin_port != ta_port) {
            if (custapp_cfg->socket_fd >= 0) {
                close(custapp_cfg->socket_fd);
                custapp_cfg->socket_fd = -1;
                os_printf("Change the protocal to %d, close the old socket\r\n", custapp_cfg->protocal);
            }
            custapp_cfg->protocal = protocal;
            custapp_cfg->target_addr.sin_addr.s_addr = ta_addr;
            custapp_cfg->target_addr.sin_port = ta_port;
    }

    /* 重建前清掉遗留 socket：参数不变时上面的 if 不会 close，
     * 直接新建会把旧 fd 覆盖泄漏——对端若还往旧连接发数据，
     * 数据会进一个没人 recv 的死 socket（表现为"怎么发都收不到"） */
    if (protocal == APP_PROTOCAL_NOR && custapp_cfg->socket_fd >= 0) {
        os_printf("close stale socket fd=%d before recreate\r\n", (int)custapp_cfg->socket_fd);
        close(custapp_cfg->socket_fd);
        custapp_cfg->socket_fd = -1;
    }

    if (protocal == APP_PROTOCAL_NOR) {
        // No socket needed for normal CUSTAPP operation
        os_printf("CUSTAPP is in normal mode, no socket created\r\n");
    } else if (protocal == APP_PROTOCAL_TCP) {
        os_printf("app: TCP connecting to %s:%d ...\r\n",
                  inet_ntoa(custapp_cfg->target_addr.sin_addr.s_addr),
                  ntohs(custapp_cfg->target_addr.sin_port));
        custapp_cfg->socket_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (custapp_cfg->socket_fd < 0) {
            os_printf("TCP socket creation failed\r\n");
        } else if (connect(custapp_cfg->socket_fd, (struct sockaddr *)&custapp_cfg->target_addr, sizeof(custapp_cfg->target_addr)) < 0) {
            os_printf("TCP connect failed, errno=%d\r\n", errno);
            close(custapp_cfg->socket_fd);
            custapp_cfg->socket_fd = -1;
        } else {
            os_printf("app: TCP connect ok, fd=%d\r\n", (int)custapp_cfg->socket_fd);
        }
    } else if (protocal == APP_PROTOCAL_UDP) {
        custapp_cfg->socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (custapp_cfg->socket_fd < 0) {
            os_printf("UDP socket creation failed\r\n");
        } else {
            os_printf("app: UDP socket ready, fd=%d\r\n", (int)custapp_cfg->socket_fd);
        }
    } else  {
        os_printf("Invalid protocal specified\r\n");
    }
    os_mutex_unlock(&app_fd_lock);
}

int32 sys_atcmd_custapp(const char *cmd, char *argv[], uint32 argc)
{
    if (argc == 1 && argv[0][0] == '?') {
        if (app_cfg.protocal != APP_PROTOCAL_NOR) {
            atcmd_printf("%s,target ip addr:%s,port:%d\r\n", app_cfg.protocal == APP_PROTOCAL_TCP ? "TCP" : "UDP", inet_ntoa(app_cfg.target_addr.sin_addr.s_addr), ntohs(app_cfg.target_addr.sin_port));
            atcmd_printf("app_tx: ok=%d, drop=%d(nofd=%d,send=%d,full=%d), q_watermark=%d/%d\r\n",
                         (int)app_tx_ok_cnt, (int)app_tx_drop_cnt, (int)app_tx_drop_nofd,
                         (int)app_tx_drop_send, (int)app_tx_drop_full,
                         (int)app_tx_q_wm, APP_TX_QUEUE_DEPTH);
            atcmd_printf("app_rx: ok=%d, drop=%d, err=%d\r\n", (int)app_rx_ok_cnt, (int)app_rx_drop_cnt, (int)app_rx_err_cnt);
        } else {
            atcmd_printf("CUSTAPP is in normal mode.Usage: AT+CUSTAPP=<protocal:0|NOR,1|TCP,2|UDP>,<ip>,<port> / AT+CUSTAPP=?\r\n");
        }
        atcmd_ok;
    } else if (argc == 3) {
        if (os_atoi(argv[0]) < APP_PROTOCAL_MAX) {
            app_socket_init(&app_cfg, os_atoi(argv[0]), inet_addr(argv[1]), htons(os_atoi(argv[2])));
            atcmd_ok;
        } else {
            atcmd_err("Invalid protocal. Usage: AT+CUSTAPP=<protocal:0|NOR,1|TCP,2|UDP>,<ip>,<port> / AT+CUSTAPP=?\r\n");
        }
    } else if(argv[0][0] == APP_PROTOCAL_NOR) {
        app_socket_init(&app_cfg, APP_PROTOCAL_NOR, 0, 0);
        atcmd_ok;
    } else {
        atcmd_err("Invalid arguments. Usage: AT+CUSTAPP=<protocal:0|NOR,1|TCP,2|UDP>,<ip>,<port> / AT+CUSTAPP=?\r\n");
    }
    return 0;
}

#ifdef CUST_UART_ETH
void ether_packet(uint8 *buf, size_t len)
{
    os_memcpy(buf, uart_eth_cfg.des_addr, 6);
    os_memcpy(buf+6, uart_eth_cfg.src_addr, 6);
    // Set the type field to 0x0800 for IPv4
    buf[12] = 0x00;
    buf[13] = 0x00;
}

int32 sys_atcmd_uart_eth(const char *cmd, char *argv[], uint32 argc)
{
    if (argc == 1 && argv[0][0] == '?') {
        os_printf("UART_ETH dest_addr is "MACSTR",src_addr is "MACSTR"\r\n", MAC2STR(uart_eth_cfg.des_addr), MAC2STR(uart_eth_cfg.src_addr));
    } else if (argc == 2) {
        if (os_strcasecmp(argv[0], "dest") == 0) {
            STR2MAC(argv[1], uart_eth_cfg.des_addr);
            os_memcpy(uart_eth_cfg.src_addr, sys_cfgs.mac, 6);
        } else {
            atcmd_err("Invalid arguments. Usage: AT+UART_ETH=<dest|src>,<mac> / AT+UART_ETH=?\r\n");
        }
    } else {
        atcmd_err("Invalid arguments. Usage: AT+UART_ETH=<dest|src>,<mac> / AT+UART_ETH=?\r\n");
    }
    atcmd_ok;
	return 0;
}
#endif