// ============================================================================
//  AP+STA 并存实现
//
//  设计约束和踩过的坑见 ApSta.h 顶部的注释。
// ============================================================================

#include "ApSta.h"

#include <WiFi.h>
#include <lwip/netif.h>
#include <lwip/ip4_addr.h>
#include <lwip/etharp.h>

extern "C" {
#include <pico/cyw43_arch.h>
#include <cyw43.h>
#include <cyw43_country.h>
}

#include "dhcpserver_ap.h"

// core 补丁提供的变量：AP 网卡指针（core 会按接口号读它）
extern "C" struct netif *__cyw43NetifAP;
// core 补丁里的收包计数（0=STA, 1=AP），诊断用
extern "C" unsigned __cyw43PktIn[2];
extern "C" unsigned __cyw43PktDrop[2];

// AP 网卡固定用 192.168.42.0/24。选这个网段是因为它和常见家用
// 网段（192.168.1.x / 0.x / 31.x）都不冲突，减少客户端路由歧义。
static const char *AP_IP   = "192.168.42.1";
static const char *AP_MASK = "255.255.255.0";
static const char *AP_GW   = "192.168.42.1";   // AP 自己就是网关

static struct netif   *s_apNetif = nullptr;
static dhcp_server_t  *s_apDhcp  = nullptr;

// 记住 AP 参数，信道变化后重建要用
static char s_apSsid[33] = {0};
static char s_apPass[64] = {0};
static bool            s_apRunning = false;

// ── AP 网卡发包 ──────────────────────────────────────────────
// 必须显式指定 CYW43_ITF_AP，否则包会从 STA 接口发出去。
static err_t apLinkOutput(struct netif *n, struct pbuf *p) {
  (void) n;
  if (!p) return ERR_ARG;
  int ret = cyw43_send_ethernet(&cyw43_state, CYW43_ITF_AP, p->tot_len,
                                (const uint8_t *)p->payload, false);
  return (ret == 0) ? ERR_OK : ERR_IF;
}

// ── AP 网卡初始化 ────────────────────────────────────────────
// 驱动自带的 cyw43_netif_init 是 static，且在 Arduino 的编译配置下
// （CYW43_LWIP=0）根本没编进来，所以这里自己写一份等价实现。
static err_t apNetifInit(struct netif *n) {
  n->linkoutput = apLinkOutput;
  n->output     = etharp_output;
  n->mtu        = 1500;
  n->flags      = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
                  NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;

  n->hwaddr_len = 6;
  cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_AP, n->hwaddr);
  n->name[0] = 'a';
  n->name[1] = 'p';
  return ERR_OK;
}

// 读 STA 当前所在信道。Pico W 只有一个射频，AP 和 STA 必须同信道，
// 否则 STA 连上路由器后射频切过去，AP 的 beacon 也跟着漂走，
// 手机按原信道扫描就找不到热点了（实测表现：「昨天能搜到，今天搜不到」）。
//
// 返回 0 表示查询失败（STA 未连接等情况）。
static uint32_t getStaChannel() {
  uint8_t buf[8] = {0};
  int err = cyw43_ioctl(&cyw43_state, CYW43_IOCTL_GET_CHANNEL,
                        sizeof(buf), buf, CYW43_ITF_STA);
  if (err != 0) return 0;
  // 结果是小端 32 位整数，驱动里的 cyw43_get_le32 不是公开接口，这里自己拼
  uint32_t ch = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) |
                ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
  return (ch >= 1 && ch <= 14) ? ch : 0;
}

bool apStaStartAP(const char *ssid, const char *pass) {
  if (s_apRunning) return true;          // 幂等：重复调用直接返回
  if (!ssid || !*ssid) return false;

  // 记下参数：信道变化导致重建时要用
  strncpy(s_apSsid, ssid, sizeof(s_apSsid) - 1);
  s_apSsid[sizeof(s_apSsid) - 1] = '\0';
  if (pass) {
    strncpy(s_apPass, pass, sizeof(s_apPass) - 1);
    s_apPass[sizeof(s_apPass) - 1] = '\0';
  } else {
    s_apPass[0] = '\0';
  }

  // 1. 开热点。绕过 WiFi.softAP()，因为它内部会先 end() 复位芯片，
  //    把已经连上的 STA 一起拆掉。
  //
  // 信道策略：AP 固定用 6，不跟随 STA。
  //
  // 两个理由：
  //   1. 12/13/14 在部分地区不被扫描（美国区设备只认 1-11）。
  //      路由器在 13 时若让 AP 跟随，热点会「存在但手机搜不到」。
  //   2. 实测确认单射频下 AP 和 STA 可以不同信道（Pico W / core 4.7.1）：
  //      AP=6、STA=13 时两侧数据面都正常，AP 侧 ping 2ms、DHCP 正常、
  //      pkt_drop_ap=0。芯片分时处理两个信道。
  //
  // 选 6 是因为它是 2.4G 三段互不重叠信道（1/6/11）里居中的那个。
  // 必须在 enable_ap_mode 之前设置，因为 ap_init 会读这个值。
  const uint32_t ch = 6;
  cyw43_wifi_ap_set_channel(&cyw43_state, ch);
  Serial.printf("[apsta] AP channel=%lu (fixed), STA channel=%lu\n",
                (unsigned long)ch, (unsigned long)getStaChannel());

  Serial.printf("[apsta] before enable_ap: itf_state=0x%x\n",
                (int)cyw43_state.itf_state);
  cyw43_arch_enable_ap_mode(ssid, pass,
                            pass ? CYW43_AUTH_WPA2_AES_PSK : CYW43_AUTH_OPEN);
  Serial.printf("[apsta] after  enable_ap: itf_state=0x%x ap_ssid_len=%d\n",
                (int)cyw43_state.itf_state, (int)cyw43_state.ap_ssid_len);

  // 2. 建 lwIP 网卡。用驱动内部 netif[1] 那块内存，保证和驱动状态一致。
  struct netif *n = &cyw43_state.netif[CYW43_ITF_AP];

  ip4_addr_t ip, mask, gw;
  ip4addr_aton(AP_IP,   &ip);
  ip4addr_aton(AP_MASK, &mask);
  ip4addr_aton(AP_GW,   &gw);

  // 重连场景下这块 netif 可能还挂在 lwIP 的网卡链表里
  // （cyw43_deinit 只做 cb_tcpip_deinit，Arduino 的空实现不摘链）。
  // 直接 netif_add 会返回 NULL，所以先摘再挂。
  netif_remove(n);
  if (!netif_add(n, &ip, &mask, &gw, &cyw43_state, apNetifInit, ethernet_input)) {
    Serial.println("[apsta] netif_add(AP) failed");
    return false;
  }
  netif_set_up(n);
  netif_set_link_up(n);

  // 不设 netif_set_default()：STA 保持默认路由，AP 只做被动接收，
  // 不影响原有的出网行为。

  s_apNetif = n;

  // 3. 把网卡交给 core（见 ApSta.h 里关于弱符号的说明）
  __cyw43NetifAP = n;

  // 4. 启动 DHCP。必须在 udp_bind 之前绑到 AP 网卡，
  //    否则请求会走默认网卡（STA）而收不到。
  s_apDhcp = (dhcp_server_t *)malloc(sizeof(dhcp_server_t));
  if (!s_apDhcp) {
    Serial.println("[apsta] DHCP alloc failed");
    return false;
  }
  ip_addr_t dhcpIp, dhcpNm;
  ip_addr_copy(dhcpIp, ip);
  ip_addr_copy(dhcpNm, mask);
  dhcp_server_init_netif(s_apDhcp, &dhcpIp, &dhcpNm, n);

  if (!s_apDhcp->udp) {
    Serial.println("[apsta] DHCP server failed to start");
    return false;
  }

  s_apRunning = true;
  Serial.printf("[apsta] AP up: ssid=%s ip=%s\n", ssid, AP_IP);
  return true;
}

// STA 重连，不碰无线芯片。
//
// 为什么不用 WiFi.begin()：
// Arduino 的 WiFiClass::begin() 内部走 _beginInternal()，第一句就是
// end() → cyw43_deinit()，把整个芯片复位。后果有两个：
//   1. 自建的 AP 网卡连同 DHCP server 一起被销毁，热点消失
//   2. 下次重建 AP 时 netif_add 又要占一个新编号，累积下去（实测到 9）
//
// 直接调 cyw43_wifi_join 就没这些问题：它只做 join，芯片状态不变，
// AP 完全不受影响。
bool apStaReconnect(const char *ssid, const char *pass) {
  if (!ssid || !*ssid) return false;

  uint32_t auth = (pass && *pass) ? CYW43_AUTH_WPA2_AES_PSK : CYW43_AUTH_OPEN;
  size_t keyLen = (pass && *pass) ? strlen(pass) : 0;

  int err = cyw43_wifi_join(&cyw43_state,
                            strlen(ssid), (const uint8_t *)ssid,
                            keyLen, (const uint8_t *)(pass ? pass : ""),
                            auth, nullptr, 0);
  Serial.printf("[apsta] reconnect -> %d (%s)\n", err, ssid);
  return err == 0;
}

bool apStaAPRunning() {
  return s_apRunning;
}

IPAddress apStaAPIP() {
  if (!s_apNetif) return IPAddress((uint32_t)0);
  return IPAddress(ip4_addr_get_u32(netif_ip4_addr(s_apNetif)));
}

int apStaClientCount() {
  if (!s_apRunning) return 0;

  // 驱动没有「只查数量」的 API，只能取 MAC 列表再数。
  // 上限 8 是 DHCPS_MAX_IP，避免分配过大。
  int m = 0;
  cyw43_wifi_ap_get_max_stas(&cyw43_state, &m);
  if (m <= 0) return 0;
  if (m > 8) m = 8;

  uint8_t macs[8 * 6];
  cyw43_wifi_ap_get_stas(&cyw43_state, &m, macs);
  return m;
}

// 诊断信息（JSON）。排查「AP 能连上但数据不通」时用。
String apStaDiag() {
  String s = "{";
  s += "\"netif_set\":";   s += (__cyw43NetifAP != nullptr) ? "true" : "false";
  s += ",\"running\":";    s += s_apRunning ? "true" : "false";
  if (s_apNetif) {
    s += ",\"flags\":\"0x";   s += String(s_apNetif->flags, HEX); s += "\"";
    s += ",\"up\":";          s += (s_apNetif->flags & NETIF_FLAG_UP) ? "true" : "false";
    s += ",\"link_up\":";     s += (s_apNetif->flags & NETIF_FLAG_LINK_UP) ? "true" : "false";
    s += ",\"linkoutput\":";  s += s_apNetif->linkoutput ? "true" : "false";
    s += ",\"num\":";         s += String(s_apNetif->num);
  }
  s += ",\"itf_state\":";  s += String((int)cyw43_state.itf_state);
  s += ",\"ap_channel\":"; s += String((int)cyw43_state.ap_channel);
  s += ",\"sta_channel\":"; s += String((unsigned long)getStaChannel());
  s += ",\"pkt_in_ap\":";  s += String(__cyw43PktIn[1]);
  s += ",\"pkt_drop_ap\":"; s += String(__cyw43PktDrop[1]);
  s += ",\"dhcp\":";       s += (s_apDhcp && s_apDhcp->udp) ? "true" : "false";
  s += "}";
  return s;
}
