
/*
 * Copyright (c) 2001-2003 Swedish Institute of Computer Science.
 * All rights reserved. 
 * 
 * Redistribution and use in source and binary forms, with or without modification, 
 * are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 * 3. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission. 
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED 
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF 
 * MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT 
 * SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, 
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT 
 * OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS 
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN 
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING 
 * IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY 
 * OF SUCH DAMAGE.
 *
 * This file is part of the lwIP TCP/IP stack.
 * 
 * Author: Simon Goldschmidt
 *
 */
#ifndef LWIP_HDR_LWIPOPTS_H
#define LWIP_HDR_LWIPOPTS_H
#ifdef __cplusplus
extern "C" {
#endif
extern void hw_memcpy(void *dest, const void *src, unsigned int size);
#ifdef __cplusplus
}
#endif

#include "sys_config.h"
/*lwipt configs*/

//#define LWIP_PORTING_PRINTF
#ifdef LWIP_PORTING_PRINTF
#define lwip_printf(fmt, ...) printf("%s:%d::"fmt, __FUNCTION__, __LINE__, ##__VA_ARGS__)
#else
#define lwip_printf(fmt, ...) do{}while(0)
#endif

#ifndef LWIP_THREAD_NUM
#define LWIP_THREAD_NUM 1
#endif
#define LWIP_SYS_THREAD_POOL_N LWIP_THREAD_NUM

#ifndef MEM_LIBC_MALLOC
#define MEM_LIBC_MALLOC 1
#endif

#ifndef LWIP_TRANSPORT_ETHERNET
#define LWIP_TRANSPORT_ETHERNET       1
#endif

#ifndef MEM_SIZE
//define ram_heap size when MEM_LIBC_MALLOC is 0
#define MEM_SIZE                      (8*1024)
#endif

/* We link to special sys_arch.c (for basic non-waiting API layers unit tests) */
#define NO_SYS                      0
#ifndef LWIP_IPV4
#define LWIP_IPV4                   1
#endif

#ifndef LWIP_IPV6
#define LWIP_IPV6                   0
#endif

#if !LWIP_IPV4 && !LWIP_IPV4
#error "Either IPv4 or IPv6 must be enabled."
#endif

#define LWIP_NETIF_API              1
#define LWIP_NETIF_LOOPBACK         1

#define SYS_LIGHTWEIGHT_PROT        1
#define LWIP_NETCONN                !NO_SYS

#ifndef LWIP_RAW
#define LWIP_RAW                    0
#endif

/* TCPIP_MBOX_SIZE: 收包投递队列深度（tcpip_inpkt 用它把 pbuf 交给 tcpip 线程）。
 *
 * ⚠ 两条铁律，都是踩过的坑：
 *  (1) TCPIP_MBOX_SIZE 必须**小于** PBUF_POOL_SIZE。
 *      投递路径：空口收帧 -> pbuf_alloc(PBUF_POOL) -> tcpip_inpkt -> mbox。
 *      队列里每一条待处理的 msg 都实打实占着 1 个 PBUF_POOL 块，
 *      直到 tcpip 线程取出并走到 tcp_input/recv/pbuf_free 才归还。
 *      若 mbox > PBUF_POOL，池子会在队列填满之前先被打空（pbuf_fail 涨）。
 *  (2) TCPIP_MBOX_SIZE 必须**大于等于接收窗口段数**（TCP_WND/TCP_MSS）。
 *      窗口是对端在途数据的上限，也就是"一次能连续灌进我们多少帧"的上限。
 *      队列比窗口浅，窗口一满就必然溢出 —— 而且丢在 IP 层之下，TCP 看不见，
 *      只能靠对端 RTO 全窗重传，一次丢 1 帧要放大成 ~26 帧。
 *
 *  26-10-26 的教训：TCP_WND 24->32 段、mbox 忘记跟着放大仍是 24，
 *  结果 30 秒 inpkt_drop=22，每次丢包放大成整窗重传，速率反而
 *  从 1162 掉到 1022KB/s（-12%）。窗口和队列必须同口径放大。
 *
 *  第 (2) 条决定下限，第 (1) 条决定上限：
 *    TCP_WND(32 段) < mbox(36) < PBUF_POOL(48)，池子余 12 块给突发与处理中帧。
 * 窗口 24 段时 mbox=24 仍偶发 drop 1，所以这里给窗口 +4 的余量。
 * 26-11-02：随 TCP_WND 从 44 回到 32，mbox 同步 48 -> 36（保持 +4 余量）；
 * 这一项走 os_msgq_init 从 SYS_HEAP 动态分配，不占 .bss，是最便宜的一档。 */
#ifndef TCPIP_MBOX_SIZE
#define TCPIP_MBOX_SIZE             36
#endif

#ifndef DEFAULT_TCP_RECVMBOX_SIZE
#define DEFAULT_TCP_RECVMBOX_SIZE   10
#endif

#ifndef DEFAULT_UDP_RECVMBOX_SIZE
#define DEFAULT_UDP_RECVMBOX_SIZE   10
#endif

#ifndef DEFAULT_RAW_RECVMBOX_SIZE
#define DEFAULT_RAW_RECVMBOX_SIZE   4
#endif

#ifndef DEFAULT_ACCEPTMBOX_SIZE
#define DEFAULT_ACCEPTMBOX_SIZE     4
#endif

#ifdef LWIP_DEBUG
#ifndef TCPIP_THREAD_STACKSIZE
#define TCPIP_THREAD_STACKSIZE      4096
#endif
#else
#ifndef TCPIP_THREAD_STACKSIZE
/* 1024 对 TCP 满窗口下的递归调用链（tcp_input -> tcp_process -> tcp_output ->
 * netif->linkoutput -> netdev_send_data）偏紧，抬到 2048 留出余量。 */
#define TCPIP_THREAD_STACKSIZE      2048
#endif
#endif

/* TCPIP_THREAD_PRIO：保持 SDK 原值。
 *
 * 曾试过抬到 (OS_TASK_PRIORITY_HIGH+2)=0x52（高于 lmac_tx_task 的 0x51），
 * 假设"tcpip_thread 被 tx_task 逐帧抢走 -> LMAC 队列深度恒为 1 -> A-MPDU 只能装 1 帧"。
 * 实测：1329KB/s -> 1326KB/s，完全没动。假设不成立，已还原，不留多余变量。
 *
 * 该实验的副产品结论（有用）：提交节奏不是瓶颈。LMAC STATUS 的 dly=12:26ms 说明
 * 队列里本来就积压了 10 帧以上，MAC 有货可聚。不要再往"喂不饱"方向查。 */
#ifndef TCPIP_THREAD_PRIO
#define TCPIP_THREAD_PRIO           OS_TASK_PRIORITY_ABOVE_NORMAL
#endif

#ifdef LWIP_DEBUG
#ifndef DEFAULT_THREAD_STACKSIZE
#define DEFAULT_THREAD_STACKSIZE    512*2
#endif
#else
#ifndef DEFAULT_THREAD_STACKSIZE
#define DEFAULT_THREAD_STACKSIZE    512
#endif
#endif

#ifndef MEMP_NUM_SYS_TIMEOUT
#define MEMP_NUM_SYS_TIMEOUT        10
#endif

// 32-bit alignment
#define MEM_ALIGNMENT               4

//#define LWIP_RAM_HEAP_POINTER       lwip_ram_heap

// Number of pool pbufs.
// Each requires 1516 bytes of RAM.
/* 这是全工程最贵的一个参数，必须和 TCP_WND 一起算：
 *
 * a) lwip init.c:317 的 sanity check：
 *      TCP_WND <= PBUF_POOL_SIZE * (PBUF_POOL_BUFSIZE - 54)
 *    PBUF_POOL_BUFSIZE = align4(1460+40+14) = 1516，减去 54B 协议头
 *    -> 每块可用 1462B，所以 PBUF_POOL_SIZE >= ceil(TCP_WND / 1462)
 *
 * b) 它的代价不是"多占 1.5KB"，而是**直接按块数从 SKB_POOL 里扣**：
 *    链接脚本 gcc_csky.ld 的 SRAM 尾部是 srampool，main.c 按序划
 *      TDMA(10K) -> SYS_HEAP(50K) -> WIFI_RX_BUFF(64K) -> SKB_POOL(剩余)
 *    而 .bss 就在 srampool_start 之前，.bss 每涨 1KB，SKB_POOL 就少 1KB。
 *    SKB_POOL 是 wifi 驱动收空口帧的 skb 池（skbpool_init(...,90,...)）：
 *      PBUF_POOL=36 时 .bss≈75.6K -> SKB_POOL≈91.6K -> 90 个 skb 平均仅 1042B，
 *      **装不下一个 1514B 满帧** -> 空口收包失败 -> TCP 重传 -> 实测反而掉到 802KB/s。
 *
 * c) 结论：留余量，并保证 PBUF_POOL_SIZE > TCPIP_MBOX_SIZE（见上面对 mbox 的说明）。
 *    26-11-02：TCP_WND/SND_BUF 从 44 段回到 32 段，池子同步 56 -> 48 块。
 *    48 块(48*1462=70176 >= 46720)：sanity check 通过且留 23456B 余量。
 *    mbox=36 最多临时占 36 块，剩 12 块给突发/ARP/处理中帧/窗口周转。
 *    省下来的 8*1516=12128B 全部还给 SKB 池（.bss 104,936 -> 92,424）。
 *    ⚠ 每次调这个数，必须同步复核 main.c 里 skbpool_init() 的块数：
 *      判据是 SKB_POOL_SIZE / 块数 >= 1600（满帧 1514B + 余量）。
 *    48 块 = 72768B(pool) 时 SKB_POOL 约 84928B，块数取 38 -> 2235B/块 ✓ */
#ifndef PBUF_POOL_SIZE
#define PBUF_POOL_SIZE              48 //pbuf pool size,PBUF_POOL
#endif

// One tcp_pcb_listen is needed for each TCPServer.
// Each requires 72 bytes of RAM.
#ifndef MEMP_NUM_TCP_PCB_LISTEN
#define MEMP_NUM_TCP_PCB_LISTEN     2
#endif

// One is tcp_pcb needed for each TCPSocket.
// Each requires 196 bytes of RAM.
#ifndef MEMP_NUM_TCP_PCB
#define MEMP_NUM_TCP_PCB            4
#endif
// One udp_pcb is needed for each UDPSocket.
// Each requires 84 bytes of RAM (total rounded to multiple of 512).
#ifndef MEMP_NUM_UDP_PCB
#define MEMP_NUM_UDP_PCB            4
#endif

// Number of non-pool pbufs.
// Each requires 92 bytes of RAM.
/* 零拷贝发送（iperf 的 apiflags=0、netconn_write 的部分段）用的是 PBUF_ROM/PBUF_REF，
 * 这类 pbuf 头从 MEMP_NUM_PBUF 池里取。10 个在满窗口(16 段)下会先耗尽，
 * 表现为 tcp_write 返回 ERR_MEM，iperf 只能把 txlen 减半重试 -> 段变小、开销变大。
 *
 * 26-10-26：这个池必须 >= TCP_SND_BUF/TCP_MSS，否则"缓冲还没写满，pbuf 头先没了"。
 * 之前值 24 与 TCP_SND_BUF(24*MSS) 恰好相等 —— 零余量：第 25 段一定 ERR_MEM，
 * 而 ERR_MEM 会让 lwiperf 把 txlen 减半(730B)、减到 365B 才放弃，段被切碎。
 * 26-11-02：缓冲回到 32 段，池同步 56 -> 48（每项 16B，多 16 个仅 256B），
 * 留 16 个余量盖住零拷贝段头 + 少量 ARP/ICMP。 */
#ifndef MEMP_NUM_PBUF
#define MEMP_NUM_PBUF               48 //PBUF_REF/ROM
#endif 

// Each netbuf requires 64 bytes of RAM.
#ifndef MEMP_NUM_NETBUF
#define MEMP_NUM_NETBUF             4
#endif

/* 必须 >= TCP_SND_QUEUELEN(2*SND_BUF/MSS = 48)，否则 init.c 的 sanity check 报错。
 * 64 -> 96：**接收方向**（设备做 iperf server 时走的就是这个方向）每遇到一个乱序段
 * 就要从 TCP_SEG 池取一个 struct tcp_seg 挂到 ooseq 队列上，直到缺失的那段补到才释放。
 * 空口丢一个帧就是一片乱序，64 个在 24 段窗口下会被瞬间吃光，之后 tcp_input 只能
 * 丢弃乱序数据（表现为"窗口在走、吞吐上不去"）。96 给乱序重排留出足够余量。 */
#ifndef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG            96
#endif

#ifndef TCP_MSS
#define TCP_MSS                     1460
#endif

/* TCP sender buffer space (bytes).
 * 窗口按 BDP 算：吞吐 = WND / RTT。
 *
 * 实测轨迹（设备做 iperf client 发，两块板同一固件，30s 单流）：
 *   4 段  ->  973KB/s = 7.8Mbps
 *   24 段 -> 1163KB/s = 9.3Mbps
 *   32 段 -> 1337KB/s = 10.7Mbps   <-- 定在此处
 *   44 段 -> 1443KB/s = 11.5Mbps
 *
 * 26-11-02 定稿 32 段：目标是"稳定站上 10Mbps"，而 32 段是跨过 1250KB/s 的
 * 最小档，再往上到 44 段只多 8%，却要多付出：
 *   - .bss 92,424 -> 104,936（+12,512B，全部是 PBUF_POOL 的 8 块）
 *   - SKB 池被同额挤掉 12.5KB，每块均值从 2,235B 掉到 2,012B，余量吃紧
 *   - 峰值在途段数从 32 涨到 44，队列压力更大，更容易撞 Send to netdev error
 * 投入产出不划算，故回到 32。边际收益曲线在这里已经很平（24->32 涨 15%，
 * 32->44 只涨 8%）。
 *
 * 32 段配套的最低阵容（三铁律，缺一个就丢包）：
 *   TCP_WND(32 段) < TCPIP_MBOX_SIZE(36) < PBUF_POOL_SIZE(48)
 * 注意：>64KB 才需要 LWIP_WND_SCALE，32*1460=46720 仍在线性窗口范围内。 */
#ifndef TCP_SND_BUF
#define TCP_SND_BUF                 (32*TCP_MSS)
#endif

#ifndef TCP_SND_QUEUELEN
#define TCP_SND_QUEUELEN            (2 * TCP_SND_BUF/TCP_MSS)
#endif

#ifndef TCP_SNDLOWAT
#define TCP_SNDLOWAT                (TCP_SND_BUF/2)
#endif

#ifndef TCP_SNDQUEUELOWAT
#define TCP_SNDQUEUELOWAT           LWIP_MAX(((TCP_SND_QUEUELEN)/2), 5)
#endif

#ifndef LWIP_WND_SCALE
#define LWIP_WND_SCALE              0
#endif

#ifndef TCP_RCV_SCALE
#define TCP_RCV_SCALE               0
#endif

/* 收发窗口同口径。sanity check（core/init.c:317）：
 *   TCP_WND <= PBUF_POOL_SIZE * (PBUF_POOL_BUFSIZE - 54)
 * = 48 * (1516 - 54) = 70176，现在 32*1460 = 46720，通过且留 23456B 余量。
 *
 * 26-11-02 由 44 段回到 32 段：
 *   44 段(64240B) 是 u16 线性窗口的硬上限，但它只带来 +8% 吞吐（1337->1443KB/s），
 *   代价是 .bss +12,512B 和 SKB 池等额缩水。既然只要"站上 10Mbps"，32 段
 *   (10.7Mbps) 就够了，没必要占着 bss 换那 0.8Mbps。
 * 若将来要 >64KB 窗口，必须开 LWIP_WND_SCALE 且两端一起改，属 TCP 选项层变更。 */
#ifndef TCP_WND
#define TCP_WND                     (32*TCP_MSS)
#endif

/* TCP 定时器基准周期。lwIP 由此派生（见 priv/tcp_priv.h:119）：
 *   TCP_FAST_INTERVAL = TCP_TMR_INTERVAL      （250 -> 100）
 *   TCP_SLOW_INTERVAL = 2 * TCP_TMR_INTERVAL  （500 -> 200）
 * 默认 250ms 太粗，两个方向都吃亏：
 *   - FAST 管"延迟 ACK 兜底发送"。设备做接收端时，接收窗口是靠 ACK 通告给对端的，
 *     ACK 兜底慢一拍，对端就晚一拍才放开窗口 -> 有效 RTT 里凭空多出最多 250ms 的尾巴。
 *   - SLOW 管 RTO 判定/重传/拥塞窗口推进。空口丢一帧后要等满一个 RTO 才补发，
 *     期间窗口一直停着；500->200 等于把丢包恢复时间砍掉 60%。
 * 代价：每秒多遍历约 9 次 pcb 链表，活动 pcb 只有 1~2 个，可忽略。 */
#ifndef TCP_TMR_INTERVAL
#define TCP_TMR_INTERVAL            100
#endif

#ifndef LWIP_TCP_TIMESTAMPS
#define LWIP_TCP_TIMESTAMPS         0
#endif

#ifndef LWIP_TCPIP_CORE_LOCKING
#define LWIP_TCPIP_CORE_LOCKING     0
#endif

/**
 * LWIP_SO_SNDTIMEO==1: Enable send timeout for sockets/netconns and
 * SO_SNDTIMEO processing.
 */
#ifndef LWIP_SO_SNDTIMEO
#define LWIP_SO_SNDTIMEO                0
#endif

/**
 * LWIP_SO_RCVTIMEO==1: Enable receive timeout for sockets/netconns and
 * SO_RCVTIMEO processing.
 */
#ifndef LWIP_SO_RCVTIMEO
#define LWIP_SO_RCVTIMEO                0
#endif

#ifndef LWIP_SO_SNDRCVTIMEO_NONSTANDARD
#define LWIP_SO_SNDRCVTIMEO_NONSTANDARD 1
#endif

/**
 * MEMP_NUM_TCPIP_MSG_API: the number of struct tcpip_msg, which are used
 * for callback/timeout API communication.
 * (only needed if you use tcpip.c)
 */
#ifndef MEMP_NUM_TCPIP_MSG_API 
#define MEMP_NUM_TCPIP_MSG_API          10
#endif

/**
 * MEMP_NUM_TCPIP_MSG_INPKT: the number of struct tcpip_msg, which are used
 * for incoming packets.
 * (only needed if you use tcpip.c)
 */
/* 必须 >= TCPIP_MBOX_SIZE（否则 msg 池比队列还浅：mbox 有空位但 memp_malloc 先失败，
 * tcpip_inpkt 静默丢帧，连 "mbox full" 都不打，最难查的那种）。
 * 26-11-02：mbox 回到 36，这里同步 56 -> 48，留 12 项余量。
 * 每项 struct tcpip_msg 约 20B，多 12 项仅 240B。 */
#ifndef MEMP_NUM_TCPIP_MSG_INPKT
#define MEMP_NUM_TCPIP_MSG_INPKT        48
#endif

#ifndef MEMCPY
#define MEMCPY(dst,src,len)             hw_memcpy(dst,src,len)
#endif

/**
 * SMEMCPY: override this with care! Some compilers (e.g. gcc) can inline a
 * call to memcpy() if the length is known at compile time and is small.
 */
#ifndef SMEMCPY
#define SMEMCPY(dst,src,len)            hw_memcpy(dst,src,len)
#endif

#ifndef MEMP_NUM_REASSDATA
#define MEMP_NUM_REASSDATA          10
#endif

// One netconn is needed for each UDPSocket, TCPSocket or TCPServer.
// Each requires 236 bytes of RAM (total rounded to multiple of 512).
#ifndef MEMP_NUM_NETCONN
#define MEMP_NUM_NETCONN            6
#endif

/**
 * LWIP_SO_RCVBUF==1: Enable SO_RCVBUF processing.
 */
#ifndef TCP_QUEUE_OOSEQ
#define TCP_QUEUE_OOSEQ             1
#endif

#ifndef LWIP_DHCP
#define LWIP_DHCP                   LWIP_IPV4
#endif

#ifndef LWIP_DNS
#define LWIP_DNS                    1
#endif

#ifndef DNS_MAX_NAME_LENGTH
#define DNS_MAX_NAME_LENGTH 32
#endif

#ifndef DNS_TABLE_SIZE
#define DNS_TABLE_SIZE 1
#endif

#ifndef LWIP_SOCKET
#define LWIP_SOCKET                 1
#endif

#ifndef SO_REUSE
#define SO_REUSE                    1
#endif

#ifndef LWIP_IGMP
#define LWIP_IGMP                   0
#endif

#ifndef LWIP_COMPAT_SOCKETS
#define LWIP_COMPAT_SOCKETS         1
#endif

#ifndef LWIP_TCP_KEEPALIVE
#define LWIP_TCP_KEEPALIVE          1
#endif

// Fragmentation on, as per IPv4 default
#define LWIP_IPV6_FRAG              LWIP_IPV6

// Queuing "disabled", as per IPv4 default (so actually queues 1)
#ifndef LWIP_ND6_QUEUEING
#define LWIP_ND6_QUEUEING           0
#endif

// Debug Options
#define NETIF_DEBUG                 LWIP_DBG_OFF
#define PBUF_DEBUG                  LWIP_DBG_OFF
#define API_LIB_DEBUG               LWIP_DBG_OFF
#define API_MSG_DEBUG               LWIP_DBG_OFF
#define SOCKETS_DEBUG               LWIP_DBG_OFF
#define ICMP_DEBUG                  LWIP_DBG_OFF
#define IGMP_DEBUG                  LWIP_DBG_OFF
#define INET_DEBUG                  LWIP_DBG_OFF
#define IP_DEBUG                    LWIP_DBG_OFF
#define IP_REASS_DEBUG              LWIP_DBG_OFF
#define RAW_DEBUG                   LWIP_DBG_OFF
#define MEM_DEBUG                   LWIP_DBG_OFF
#define MEMP_DEBUG                  LWIP_DBG_OFF
#define SYS_DEBUG                   LWIP_DBG_OFF
#define TIMERS_DEBUG                LWIP_DBG_OFF
#define TCP_DEBUG                   LWIP_DBG_OFF
#define TCP_INPUT_DEBUG             LWIP_DBG_OFF
#define TCP_FR_DEBUG                LWIP_DBG_OFF
#define TCP_RTO_DEBUG               LWIP_DBG_OFF
#define TCP_CWND_DEBUG              LWIP_DBG_OFF
#define TCP_WND_DEBUG               LWIP_DBG_OFF
#define TCP_OUTPUT_DEBUG            LWIP_DBG_OFF
#define TCP_RST_DEBUG               LWIP_DBG_OFF
#define TCP_QLEN_DEBUG              LWIP_DBG_OFF
#define UDP_DEBUG                   LWIP_DBG_OFF
#define TCPIP_DEBUG                 LWIP_DBG_OFF
#define SLIP_DEBUG                  LWIP_DBG_OFF
#define DHCP_DEBUG                  LWIP_DBG_OFF
#define AUTOIP_DEBUG                LWIP_DBG_OFF
#define DNS_DEBUG                   LWIP_DBG_OFF
#define IP6_DEBUG                   LWIP_DBG_OFF

#define PPP_DEBUG                   LWIP_DBG_OFF
#define ETHARP_DEBUG                LWIP_DBG_OFF
#define UDP_LPC_EMAC                LWIP_DBG_OFF

#ifdef LWIP_DEBUG
#define MEMP_OVERFLOW_CHECK         1
#define MEMP_SANITY_CHECK           1
#else
#define LWIP_NOASSERT               1
#define LWIP_STATS                  0
#endif

#define LWIP_DBG_TYPES_ON           LWIP_DBG_ON
#define LWIP_DBG_MIN_LEVEL          LWIP_DBG_LEVEL_ALL

#ifndef LWIP_PLATFORM_BYTESWAP
#define LWIP_PLATFORM_BYTESWAP      1
#endif

#ifndef LWIP_RANDOMIZE_INITIAL_LOCAL_PORTS
#define LWIP_RANDOMIZE_INITIAL_LOCAL_PORTS 1
#endif

#ifndef MAC2STR
#define MAC2STR(a) (a)[0]&0xff, (a)[1]&0xff, (a)[2]&0xff, (a)[3]&0xff, (a)[4]&0xff, (a)[5]&0xff
#define MACSTR "%02x:%02x:%02x:%02x:%02x:%02x"
#endif
    
#ifndef STR2MAC
#define STR2MAC(s, a) str2mac((const uint8 *)(s), (uint8 *)(a))
#endif


#if LWIP_TRANSPORT_ETHERNET

// Broadcast
#ifndef IP_SOF_BROADCAST
#define IP_SOF_BROADCAST            0
#endif

#ifndef IP_SOF_BROADCAST_RECV
#define IP_SOF_BROADCAST_RECV       0
#endif

#ifndef LWIP_BROADCAST_PING
#define LWIP_BROADCAST_PING         0
#endif

#ifndef LWIP_CHECKSUM_ON_COPY
#define LWIP_CHECKSUM_ON_COPY       0
#endif

#ifndef LWIP_NETIF_HOSTNAME
#define LWIP_NETIF_HOSTNAME         0
#endif

#ifndef LWIP_NETIF_STATUS_CALLBACK
#define LWIP_NETIF_STATUS_CALLBACK  0
#endif

#ifndef LWIP_NETIF_LINK_CALLBACK
#define LWIP_NETIF_LINK_CALLBACK    0
#endif

#elif LWIP_TRANSPORT_PPP

#define TCP_SND_BUF                     (3 * 536)
#define TCP_WND                         (2 * 536)

#define LWIP_ARP 0

#define PPP_SUPPORT 0
#define CHAP_SUPPORT                    1
#define PAP_SUPPORT                     1
#define PPP_THREAD_STACKSIZE            4*192
#define PPP_THREAD_PRIO 0

#define MAXNAMELEN                      64     /* max length of hostname or name for auth */
#define MAXSECRETLEN                    64

#define MEM_OVERFLOW_CHECK              0

#else
#error A transport mechanism (Ethernet or PPP) must be defined
#endif
#endif /* LWIPOPTS_H_ */
