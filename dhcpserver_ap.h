// ============================================================================
//  DHCP server（本地扩展版）
//
//  目的：原版 dhcpserver 的 UDP socket 只绑 lwIP 默认网卡，AP+STA 并存时会绑到
//  STA 上，AP 客户端发来的 DHCP 请求收不到，表现为「手机能搜到热点但连不上」。
//
//  这里复用 Arduino 库原版的结构体定义（避免重复声明冲突），
//  只额外提供一个能指定网卡的初始化函数。
// ============================================================================
#ifndef PICO_HID_BRIDGE_DHCPSERVER_AP_H
#define PICO_HID_BRIDGE_DHCPSERVER_AP_H

#ifdef __cplusplus
extern "C" {
#endif

// 直接用库里的类型和常量，不重复定义
#include "dhcpserver/dhcpserver.h"

struct netif;

// 和 dhcp_server_init 一样，但把 UDP socket 绑到指定网卡。
// lwIP 要求 udp_bind_netif 必须在 udp_bind 之前调用，所以不能用
// 「先 init 再 bind_netif」的方式补，必须在内部改。
void dhcp_server_init_netif(dhcp_server_t *d, ip_addr_t *ip, ip_addr_t *nm,
                            struct netif *n);

#ifdef __cplusplus
}
#endif

#endif // PICO_HID_BRIDGE_DHCPSERVER_AP_H
