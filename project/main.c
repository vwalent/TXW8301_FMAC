#include "basic_include.h"
#include "lib/lmac/lmac.h"
#include "lib/skb/skb.h"
#include "lib/skb/skb_list.h"
#include "lib/bus/macbus/mac_bus.h"
#include "lib/atcmd/libatcmd.h"
#include "lib/bus/xmodem/xmodem.h"
#include "lib/net/skmonitor/skmonitor.h"
#include "lib/net/dhcpd/dhcpd.h"
#include "lib/net/utils.h"
#include "lib/umac/ieee80211.h"
#include "lib/umac/wifi_mgr.h"
#include "lib/umac/wifi_cfg.h"
#include "lib/common/atcmd.h"
#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/sys.h"
#include "lwip/ip_addr.h"
#include "lwip/tcpip.h"
#include "netif/ethernetif.h"
#include "lib/net/skmonitor/skmonitor.h"
#include "pairled.h"
#include "syscfg.h"
#ifdef MULTI_WAKEUP
#include "lib/common/sleep_api.h"
#include "hal/gpio.h"
#include "lib/lmac/lmac.h"
#include "lib/common/dsleepdata.h"
#endif
#include "cust_app.h"
#include "atcmd.c"
#include "lwip/inet.h"

static struct os_work main_wk;
extern uint32_t srampool_start;
extern uint32_t srampool_end;
struct system_status  sys_status=
{
    .dbg_lmac=2,
};

void *lmacops;

extern void sys_check_wkreason(uint8 type);
extern void lmac_transceive_statics(uint8 en);
extern sysevt_hdl_res sys_event_hdl(uint32 event_id, uint32 data, uint32 priv);
int32 sys_ieee80211_event_cb(uint8 ifidx, uint16 evt, uint32 param1, uint32 param2);

#ifdef MULTI_WAKEUP
//这个示例实现了4个唤醒源的情况
//1，按键唤醒，跟PIR唤醒通过“逻辑或”电路连到IOB4；无论是保活休眠/断线休眠，都可以唤醒；唤醒后查询到原因是DSLEEP_WK_REASON_IO
//2，PIR唤醒，连到IOB2，同时通过“逻辑或”电路连到IOB4；无论是保活休眠/断线休眠，都可以唤醒；唤醒后查询到原因是DSLEEP_WK_REASON_PIR
//3，BAT低电唤醒，用IOA12连到BAT分压采样电路（因为IOA12满幅度1.1v）；只有保活休眠可以唤醒，断线休眠无法唤醒；唤醒后查询到原因是DSLEEP_WK_REASON_LOW_BAT
//4，其他IO唤醒，连到IOB3；只有保活休眠可以唤醒，断线休眠无法唤醒；唤醒后查询到原因是DSLEEP_WK_REASON_OTHER（用户要自定义这个唤醒原因），扩展用

#ifdef LOW_BAT_WAKEUP
//注意，用了IOA12做BAT检测，需要将打印串口切一下：将UART_TX_PA31宏打开
// __at_section(".dsleep_data") uint32 *bat_vol_chk_interval;
struct user_param{
    uint32 bat_vol_chk_interval;
    uint32 count;
};
char usr_string[100];
__at_section(".dsleep_data") struct user_param *user_data;
#endif

__at_section(".dsleep_text") void system_sleep_enter_hook(void){
    //软件pir检测demo代码
    //注意首先要通过接口设置唤醒IO，这个例子是PB4，上升沿唤醒
    //按键和PIR逻辑或后连到PB4，PIR再单独连到PB2，如果有更多唤醒源，也可以用其他IO照样设置
    system_sleep_config(SLEEP_SETCFG_GPIOB_RESV, BIT(2)|BIT(3), 0);
    gpio_set_dir(PB_2, GPIO_DIR_INPUT);
    gpio_set_mode(PB_2, GPIO_PULL_DOWN, GPIO_PULL_LEVEL_100K);//可以考虑外部下拉更大电阻省功耗
    gpio_set_dir(PB_3, GPIO_DIR_INPUT);
    gpio_set_mode(PB_3, GPIO_PULL_DOWN, GPIO_PULL_LEVEL_100K);//可以考虑外部下拉更大电阻省功耗

#ifdef LOW_BAT_WAKEUP
    //ADC采样要300uS, 可以每隔几个保活窗口采样一次，避免功耗上升较明显
    user_data = (struct user_param *)sys_sleepdata_request(SYSTEM_SLEEPDATA_ID_USER, sizeof(struct user_param));
    user_data->bat_vol_chk_interval = 2;
    user_data->count = 4;
    _os_snprintf(usr_string, 100, "bat_vol_chk_interval=%d, count=%d", user_data->bat_vol_chk_interval, user_data->count);
    dsleep_print(usr_string);
#endif
};

struct dsleep_cfg *dsleep_cfg_get(void);
__at_section(".dsleep_text") void system_sleep_wakeup_hook(void){
    //注意wakeup_hook里面不能加打印，会影响保活唤醒的窗口时序！！！

    struct dsleep_cfg *cfg = dsleep_cfg_get();

    //按键/pir检测demo代码（由于同时连到唤醒Pin（IOB4），可以在纯休眠的时候唤醒）
    //1，如果拉高PB4，但是不拉高PB2，唤醒reason：DSLEEP_WK_REASON_IO
    //2，如果同时拉高PB4和PB2，唤醒reason：DSLEEP_WK_REASON_PIR
    // 一开始的唤醒原因会是IO，通过查询IOB2再区分是不是PIR
    int32 io_val = 0;

    if (cfg->psdata.wk_reason == DSLEEP_WK_REASON_IO) {
        // 唤醒后只能使用非掉电域函数读取IO
        io_val = dsleep_gpio_get_val(PB_2);

        if (io_val == 1) {
            cfg->psdata.wk_reason = DSLEEP_WK_REASON_PIR; // PIR唤醒原因
        }

        return;
    }

#ifdef LOW_BAT_WAKEUP
    //低电唤醒检测代码（只在保活休眠的场景才检测到这个唤醒，不能在断线休眠的时候唤醒）
    uint16 bat_vol;

    //adc sampling will take about 300uA
    user_data->bat_vol_chk_interval++;
    user_data->count++;
    if(user_data->bat_vol_chk_interval == 3){//由于ADC采样会增加保活窗口时间，这里设置3个保活周期查一次电量，也可以根据需要调更久
        dsleep_gpio_set_val(PA_2, 1);
        adkey_init();
        bat_vol = io_input_meas_mv();

        if (bat_vol < 500) {//可以根据需要来修改判断阈值
            cfg->psdata.wk_reason = DSLEEP_WK_REASON_LOW_BAT;
            system_sleep_reset();
        }
        user_data->bat_vol_chk_interval = 0;
        dsleep_gpio_set_val(PA_2, 0);
    }
#endif

    //其他IO唤醒代码；由于不连到唤醒pin（IOB4），只在保活休眠的场景才检测到这个唤醒，不能在断线休眠的时候唤醒；
    if (dsleep_gpio_get_val(PB_3) == 1) {
        //cfg->psdata.wk_reason = DSLEEP_WK_REASON_OTHER;//原因靠客户扩展
        system_sleep_reset();
    }
}
#endif

// struct dsleep_cfg *dsleep_cfg_get(void);
// #include "lib/common/sleep_api.h"
// #include "hal/gpio.h"
// #include "lib/lmac/lmac.h"
// #include "lib/common/dsleepdata.h"
// void cust_test(void)
// {
//     uint16 bat_vol;
//     uint32 *bat_vol_chk_interval = 0;
//     struct dsleep_cfg *cfg = dsleep_cfg_get();

//     // //adc sampling will take about 300uA
//     // (*bat_vol_chk_interval) ++;
//     // if(*bat_vol_chk_interval == 3){//由于ADC采样会增加保活窗口时间，这里设置3个保活周期查一次电量，也可以根据需要调更久
//         dsleep_gpio_set_val(PA_2, 1);
//         adkey_init();
//         bat_vol = io_input_meas_mv();

//         os_printf("bat_vol=%d\r\n", bat_vol);

//     //     if (bat_vol < 500) {//可以根据需要来修改判断阈值
//     //         cfg->psdata.wk_reason = DSLEEP_WK_REASON_LOW_BAT;
//     //         // system_sleep_reset();
//     //     }
//     //     *bat_vol_chk_interval = 0;
//         dsleep_gpio_set_val(PA_2, 0);
//     // }
//     //用户可以在这里添加自己的测试代码
// }

int32 wifi_proc_drvcmd_cust(uint16 cmd_id, uint8 *data, uint32 len, void *hdr)
{
    // printf("wifi_proc_drvcmd_cust: cmd_id=0x%x, len=%d\r\n", cmd_id, len);
    /*
       cmd_id: driver cmd id (from host driver).
       data  : cmd data.
       len   : cmd data length.
       hdr   : cmd info, just used to call host_cmd_resp API.

       1. parse cmd data, do some thing if you need.

       2. send cmd response to host: 
          // has no additional response data.
          host_cmd_resp(return_value, NULL, 0, hdr);
          
          // has some additional response data.
          host_cmd_resp(return_value, reponse_data, response_data_length, hdr);
          
       3. return RET_OK if the driver cmd has been processed, else return -ENOTSUPP.

       you can process any driver cmd in this function.
    */
#ifdef CUST_APP_TRANSP
    switch (cmd_id) {
        case HGIC_CMD_SET_CUST_TRANSP:{
            unsigned char ip_str[16];
			unsigned int ip_addr = get_unaligned_le32(data);
            unsigned int port = get_unaligned_le32(data+4);
            if( len == 8 && data[0] != 0 && port != 0) {
                os_sprintf(ip_str, IPSTR, IP2STR_N(ip_addr));
                // printf("HGIC_CMD_SET_CUST_TRANSP: %s:%d\r\n", ip_str, port);
                // host_cmd_resp(RET_OK, NULL, 0, hdr);
				app_socket_init(&app_cfg, APP_PROTOCAL_TCP, ip_addr, htons(port));
                host_cmd_resp(RET_OK, NULL, 0, hdr);
                return RET_OK;
            }
		}
			break;
        default:
            break;
    }
#endif
    return -ENOTSUPP;
}

__init static void sys_cfg_load(void)
{
    int32 ret = RET_ERR;
    uint8 no_flash = 0;

    ret = syscfg_init("syscfg", &sys_cfgs, sizeof(sys_cfgs));
    if (ret == RET_OK) {
        return;
    }

    os_printf("use default params.\r\n");
    no_flash = (ret == -ENXIO) ? 1: 0;
    syscfg_set_default_val(no_flash);
    syscfg_save();
}

__init static void sys_wifi_ap_init(void)
{
    ieee80211_iface_create_ap(WIFI_MODE_AP, IEEE80211_BAND_S1GHZ);
    ieee80211_pair_enable(WIFI_MODE_AP, WIFI_PAIR_MAGIC);
    wificfg_flush(WIFI_MODE_AP);
}

__init static void sys_wifi_sta_init(void)
{
    ieee80211_iface_create_sta(WIFI_MODE_STA, IEEE80211_BAND_S1GHZ);
    ieee80211_pair_enable(WIFI_MODE_STA, WIFI_PAIR_MAGIC);
    ieee80211_conf_stabr_table(WIFI_MODE_STA, 128, 10 * 60);
    wificfg_flush(WIFI_MODE_STA);
}

__init static void sys_wifi_wnbap_init(void)
{
    ieee80211_iface_create_wnbap(WIFI_MODE_WNBAP, IEEE80211_BAND_S1GHZ);
    ieee80211_pair_enable(WIFI_MODE_WNBAP, WIFI_PAIR_MAGIC);
    wificfg_flush(WIFI_MODE_WNBAP);
}

__init static void sys_wifi_wnbsta_init(void)
{
    ieee80211_iface_create_wnbsta(WIFI_MODE_WNBSTA, IEEE80211_BAND_S1GHZ);
    ieee80211_pair_enable(WIFI_MODE_WNBSTA, WIFI_PAIR_MAGIC);
    ieee80211_wnb_roam_enable(WIFI_MODE_WNBSTA);
    wificfg_flush(WIFI_MODE_WNBSTA);
}

__init static void sys_wifi_start(void)
{
    uint8 ifidx = wificfg_get_ifidx(sys_cfgs.wifi_mode, 0);

    if (ifidx < 0) {
        ieee80211_iface_start(WIFI_MODE_AP);
        ieee80211_iface_start(WIFI_MODE_WNBAP);
    } else {
        ieee80211_iface_start(ifidx);
    }
}

__init static void sys_wifi_start_acs(void *ops)
{
    int32 ret;
    struct lmac_acs_ctl acs_ctl;

    if (sys_cfgs.channel == 0 && MODE_IS_AP(sys_cfgs.wifi_mode)) {
        acs_ctl.enable     = sys_cfgs.acs_enable;
        acs_ctl.scan_ms    = sys_cfgs.acs_tmo;
        acs_ctl.chn_bitmap = ~0;
        ret = lmac_start_acs(ops, &acs_ctl, 1);  //阻塞式扫描
        if (ret != RET_ERR) {
            sys_cfgs.channel = ret;
        }
    }
}

__init static void sys_wifi_init(void)
{
    struct lmac_init_param lparam;
    struct ieee80211_initparam param;

    /* 第 3 个参数是 skb 池的**最大块数**，它决定了单块平均大小：
     *   SKB_POOL_SIZE / max
     * 这块内存是 .bss 之后剩下的全部，PBUF_POOL_SIZE 每加一块就少 1516B。
     *
     * 26-10-27 第二轮教训（很重要）：
     *   上一版取 36 块，实测出现 `Send to netdev error,ret:-1` —— 那是
     *   alloc_skb() 返回 NULL 被 ethernetif 转成 ERR_MEM。**块数不够发**。
     *   这个错误反过来证明了一件事：一次 tcp_output 确实把几十帧灌进了
     *   LMAC 的待发队列（否则 36 个 skb 不可能被吃光）。所以 skb 池必须按
     *   "最坏情况下队列里能压多少帧"来定，而不是按平均速率算。
     *
     * 26-11-02 定稿：PBUF_POOL 回到 48 块（配合 TCP_WND 32 段），
     *   链接实测 SKB_POOL = 716800 - (412472 + 92424 + 10240 + 51200 + 65536)
     *                    = 84928B。
     *   取 38 块 -> 2235B/块，装 1514B 满帧后余 721B，很宽松。
     *   （44 段窗口那版取 42 块只有 1724B/块，正是因为 bss 多吃掉 12.5KB；
     *     回到 32 段后池子整体变大，块数不必再加。）
     *
     * ⚠ 每次改 PBUF_POOL_SIZE，这里都要按 SKB_POOL_SIZE/max >= 1600 复核；
     *   单块小于 1514B 会直接装不下满帧 -> 空口收包/发包失败 -> "莫名其妙掉速"。 */
    skbpool_init(SKB_POOL_ADDR, (uint32)SKB_POOL_SIZE, 38, 0);
    os_memset(&lparam, 0, sizeof(lparam));
    lparam.rxbuf = WIFI_RX_BUFF_ADDR;
    lparam.rxbuf_size = WIFI_RX_BUFF_SIZE;
    lparam.tdma_buff = TDMA_BUFF_ADDR;
    lparam.tdma_buff_size = TDMA_BUFF_SIZE;

#ifdef MACBUS_USB
    lparam.uart_tx_io = 1;//pa11
#else
    #ifdef UART_TX_PA31
        lparam.uart_tx_io = 2;//pa31
    #else
        lparam.uart_tx_io = 0;//pa13
    #endif
#endif
    //os_printf("uart_tx_io=%d in main\r\n",lparam.uart_tx_io);

#ifdef DUAL_ANT_OPT
    lparam.dual_ant = 1;//enable dual ant
    lparam.dual_ant_ctrl_io = ANT_CTRL_PIN;
#else
    lparam.dual_ant = 0;//disable dual ant
#endif

    lmacops = lmac_ah_init(&lparam);
    syscfg_set_default_chanlist();

    os_memset(&param, 0, sizeof(param));
    param.vif_maxcnt = 4;
    param.sta_maxcnt = sys_cfgs.sta_max ? sys_cfgs.sta_max : 8;
    param.bss_maxcnt = 32;
    param.bss_lifetime  = 300; //300 seconds
    param.evt_cb = sys_ieee80211_event_cb;

    ieee80211_init(&param);
    ieee80211_support_txw830x(lmacops);
    wifi_mgr_init(FMAC_MAC_BUS, WIFIMGR_FRM_TYPE, DRV_AGGSIZE, lmacops, NULL);

    ieee80211_deliver_init(128, 60);

#if WIFI_AP_SUPPORT
    sys_wifi_ap_init();
#endif

#if WIFI_STA_SUPPORT
    sys_wifi_sta_init();
#endif

#if WIFI_WNBAP_SUPPORT
    sys_wifi_wnbap_init();
#endif

#if WIFI_WNBSTA_SUPPORT
    sys_wifi_wnbsta_init();
#endif

#ifdef CONFIG_SLEEP
#if WIFI_PSALIVE_SUPPORT
    wifi_mgr_enable_psalive();
#endif

#if WIFI_PSCONNECT_SUPPORT
    wifi_mgr_enable_psconnect();
#endif
#endif

#if WIFI_MGR_CMD
    wifi_mgrcmd_enable();
#endif

#if WIFI_DHCPC_SUPPORT
    wifi_mgr_enable_dhcpc();
#endif
    sys_wifi_start();
    sys_wifi_start_acs(lmacops);
}

__init static void sys_network_init(void)
{
#if SYS_NETWORK_SUPPORT
    ip_addr_t ipaddr, netmask, gw;
    struct netdev *ndev;

    tcpip_init(NULL, NULL);
    sock_monitor_init();

    /*register wifi netif: w0*/
    ndev = (struct netdev *)dev_get(HG_WIFI0_DEVID);
    if (ndev) {
        struct netif *nif;

        /* 双板用同一份固件，sys_cfgs 默认地址两边都是 10.10.10.1，若不区分角色
         * 会撞地址、ARP 互相顶掉，表现为"能关联但 ping 不通"。
         * AP 走配置里的地址（客户可改），STA 固定到 .2 以便双板压测。
         * 量产若只烧单角色，把下面的 STA 分支改回 sys_cfgs.ipaddr 即可。 */
        if (MODE_IS_AP(sys_cfgs.wifi_mode))
            ipaddr.addr  = sys_cfgs.ipaddr;
        else
            ipaddr.addr  = 0x020A0A0A;   /* 10.10.10.2 */
        netmask.addr = sys_cfgs.netmask;
        gw.addr      = sys_cfgs.gw_ip;
        lwip_netif_add(ndev, "w0", &ipaddr, &netmask, &gw);
        lwip_netif_set_default(ndev);

        /* 双板互 ping / 静态 IP 排查的第一现场：这里打的是真正写进 netif 的值。
         * sys_cfgs 会被三处改掉 —— 上电从 flash 读回旧配置、DHCPC_DONE 事件回写、
         * AT 设置，所以"我以为配的是 x.x.x.x"和"实际生效的 IP"经常不是一回事，
         * 必须以这行日志为准。 */
        nif = netif_find("w0");
        if (nif) {
            os_printf("netif w0: mode=%s ip="IPSTR" mask="IPSTR" gw="IPSTR"\r\n",
                      MODE_IS_AP(sys_cfgs.wifi_mode) ? "AP" : "STA",
                      IP2STR_N(nif->ip_addr.addr),
                      IP2STR_N(nif->netmask.addr),
                      IP2STR_N(nif->gw.addr));
        }

        /* AP 模式不要启 DHCP client：AP 自己就是地址源，对着自己的 BSS 发
         * DISCOVER 没人应答只会白白重试；更糟的是万一周围有别的 DHCP server
         * 应答了，DHCPC_DONE 会把 sys_cfgs.ipaddr 覆盖成租约地址（auto_save=1
         * 还会存进 flash），下次上电 AP 的地址就"自己变了"，
         * 外在表现就是 STA ping AP 一直超时。 */
        if (sys_cfgs.dhcpc_en && !MODE_IS_AP(sys_cfgs.wifi_mode)) {
            sys_status.dhcpc_done = 0;
            lwip_netif_set_dhcp2("w0", 1);
        }
    }
#endif
}

__init static void sys_app_init(void)
{
#if SYS_APP_SNTP
    sntp_client_init("ntp.aliyun.com", 60);
#endif

#if SYS_APP_PAIR
    sys_pairled_init();
#endif

#if SYS_APP_DSLEEP_TEST
    dsleep_test_init(DSLEEP_TEST_SVR, 200);
#endif

#if SYS_APP_WNBOTA
    wnb_ota_init();
#endif

#if SYS_APP_NETLOG
    netlog_init(64320);
#endif

}

#if (WIFI_STA_SUPPORT || WIFI_WNBSTA_SUPPORT) && SYS_NETWORK_SUPPORT
static void sys_dhcpc_check(void)
{
    if (sys_cfgs.dhcpc_en && !sys_status.dhcpc_done) {
        ip_addr_t ip = lwip_netif_get_ip2("w0");
        if (ip.addr == 0) {
            lwip_netif_set_dhcp2("w0", 1);
        }
    }
}
#endif

static void sys_print_dbgtime(uint32 *buff, uint32 size)
{
#if SYS_APP_SNTP
    struct timeval tv;
    gettimeofday(&tv, 0);
    tv.tv_sec  += 8 * 3600; //时区
    os_printf("system time: %s\r\n", ctime((const time_t *)&tv.tv_sec));
#endif
}

static void sys_print_dbgtop(uint32 *buff, uint32 size)
{
    if (sys_status.dbg_top) {  //打印CPU使用率
        cpu_loading_print(sys_status.dbg_top == 2, (struct os_task_info *)buff, size / sizeof(struct os_task_info));
    }
}

static void sys_print_dbgheap(uint32 *buff, uint32 size)
{
    if (sys_status.dbg_heap) { //打印Heap使用情况
        sysheap_status(&sram_heap, buff, size / 4, 0);
#ifdef PSRAM_HEAP
        sysheap_status(&psram_heap, buff, size / 4, 0);
#endif
    } else {
    }
}

void sys_print_dbglmac(uint32 *buff, uint32 size)
{
    if (sys_status.dbg_lmac) {
        lmac_transceive_statics(sys_status.dbg_lmac);
    }
}

void sys_print_dbgumac(uint32 *buff, uint32 size)
{
    if (sys_status.dbg_umac) { //打印WIFI调试信息
        os_printf("-----------------------------------------------------\r\n");
        ieee80211_status((uint8 *)buff, size);
    }
}

static void sys_print_dbgnet(uint32 *buff, uint32 size)
{
    struct netif *nif;

    if (sys_status.dbg_net) {
        os_printf("-----------------------------------------------------\r\n");
        os_printf("Network Info:\r\n");
        nif = netif_find("w0");
        if (nif) {
            os_printf("  w0: (%s) "IPSTR"/"IPSTR"/"IPSTR"\r\n",
                      (sys_cfgs.dhcpc_en && sys_status.dhcpc_done) ? "DHCP" : "Static",
                      IP2STR_N(ip_addr_get_ip4_u32(&nif->ip_addr)),
                      IP2STR_N(ip_addr_get_ip4_u32(&nif->netmask)),
                      IP2STR_N(ip_addr_get_ip4_u32(&nif->gw)));
        }

        nif = netif_find("e0");
        if (nif) {
            os_printf("  e0: (%s) "IPSTR"/"IPSTR"/"IPSTR"\r\n", sys_cfgs.dhcpc_en ? "DHCP" : "Static",
                      IP2STR_N(ip_addr_get_ip4_u32(&nif->ip_addr)),
                      IP2STR_N(ip_addr_get_ip4_u32(&nif->netmask)),
                      IP2STR_N(ip_addr_get_ip4_u32(&nif->gw)));
        }

#if IP_NAT
        os_printf("-----------------------------------------------------\r\n");
        ip4_nat_status();
#endif

    }
}

static void sys_dbginfo_print(void)
{
    static int8 print_interval = 0;
    // flash_earse_temp();
#ifdef LOW_BAT_WAKEUP
    struct user_param * user_d;
#endif
#if 0
    static uint32 _print_buf[256];
#else
    uint32 _print_buf[256];
    ASSERT(sizeof(_print_buf) < 1600); //使用task堆栈，避免堆栈溢出
#endif

    if (print_interval++ >= 5) { // 5秒打印一次
        sys_print_dbgtop(_print_buf, sizeof(_print_buf));
        sys_print_dbgheap(_print_buf, sizeof(_print_buf));
        sys_print_dbglmac(_print_buf, sizeof(_print_buf));
        sys_print_dbgumac(_print_buf, sizeof(_print_buf));
        sys_print_dbgtime(_print_buf, sizeof(_print_buf));
        sys_print_dbgnet(_print_buf, sizeof(_print_buf));
        print_interval = 0;
#ifdef LOW_BAT_WAKEUP
        user_d = (struct user_param *)sys_sleepdata_get(SYSTEM_SLEEPDATA_ID_USER);
        os_printf("bat_vol_chk_interval: %lu, count: %lu\r\n", user_d->bat_vol_chk_interval, user_d->count);
#endif
    }
}


static int32 sys_main_loop(struct os_work *work)
{
    sys_dbginfo_print();

#if (WIFI_STA_SUPPORT || WIFI_WNBSTA_SUPPORT) && SYS_NETWORK_SUPPORT
    sys_dhcpc_check();
#endif

    // cust_test();

    /*run again after 1000 ms.*/
    os_run_work_delay(&main_wk, 1000);
    return 0;
}

__init int main(void)
{
    extern uint32 __sinit, __einit;
    mcu_watchdog_timeout(5);
    sys_cfg_load();
    syscfg_check();
    sys_event_init(32);
    sys_event_take(0xffffffff, sys_event_hdl, 0);
    sys_errlog_init(0, 2048);
    sys_atcmd_init();
    sys_wifi_init();
    sys_network_init();
    sys_app_init();
    OS_WORK_INIT(&main_wk, sys_main_loop, 0);
    os_run_work_delay(&main_wk, 1000);
    sys_check_wkreason(WKREASON_START_UP);
    sysheap_collect_init(&sram_heap, (uint32)&__sinit, (uint32)&__einit);
    return 0;
}

