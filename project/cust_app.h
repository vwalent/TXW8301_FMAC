#ifndef __CUST_APP_H_
#define __CUST_APP_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "osal/string.h"
#include "lwip/sockets.h"
#include "lib/atcmd/libatcmd.h"
#include "lib/syscfg/syscfg.h"
#include "syscfg.h"
#include "lib/umac/wifi_cfg.h"

enum app_protol {
    APP_PROTOCAL_NOR = 0,
    APP_PROTOCAL_TCP = 1,
    APP_PROTOCAL_UDP = 2,
    APP_PROTOCAL_MAX,
};

struct app_config {
    enum app_protol protocal;
    struct sockaddr_in target_addr;
    int socket_fd;
};

struct cust_uart_eth_config {
    uint8 des_addr[6];
    uint8 src_addr[6];
};

extern struct app_config app_cfg;
extern struct cust_uart_eth_config uart_eth_cfg;

/*
 * app_tx 发送队列（透传模式下总线接收任务 → 独立发送任务的解耦通道）
 *
 * 用法：bus task 收到一帧后调用 app_tx_submit()，把 buf 的所有权连同
 * "发送完成后如何归还" 的 release 回调一起移交；app_tx_task 出队后
 * 阻塞 send（背压只压队列，不压总线任务），发完调 release(priv) 归还。
 *   - UART：buf 是每帧 os_malloc 的，release = os_free
 *   - SDIO：buf 是静态 rx 缓冲，release = 重新挂上 sdio_slave_read（re-arm）
 *
 * 队列满返回非 0，调用方按"丢帧"处理并自行回收 buf。
 */
#define APP_TX_QUEUE_DEPTH  4

typedef void (*app_tx_release)(void *priv);

int32 app_tx_submit(uint8 *buf, uint32 len, app_tx_release release, void *priv);

/* 统计（AT+CUSTAPP=? 里输出） */
extern volatile uint32 app_tx_ok_cnt;    /* 发送成功帧数           */
extern volatile uint32 app_tx_drop_cnt;  /* 丢帧数（=下面三项之和） */
extern volatile uint32 app_tx_drop_nofd; /*   无连接时丢帧         */
extern volatile uint32 app_tx_drop_send; /*   send() 失败丢帧      */
extern volatile uint32 app_tx_drop_full; /*   队列满丢帧           */
extern volatile uint32 app_tx_q_wm;      /* 队列历史最高水位       */
extern volatile uint32 app_rx_ok_cnt;    /* 上行（空口→总线）成功帧数 */
extern volatile uint32 app_rx_drop_cnt;  /* 上行失败帧数           */
extern volatile uint32 app_rx_err_cnt;   /* recv 对端关闭计数      */

void app_socket_init(struct app_config * custapp_cfg, uint16 protocal, in_addr_t ta_addr, in_port_t ta_port);
void app_send(void *buf, size_t count);
int32 sys_atcmd_custapp(const char *cmd, char *argv[], uint32 argc);

void ether_packet(uint8 *buf, size_t count);
int32 sys_atcmd_uart_eth(const char *cmd, char *argv[], uint32 argc);
void test(void);

#ifdef __cplusplus
}
#endif

#endif
