// ============================================================================
//  AP+STA 并存支持
//
//  arduino-pico 官方 core 只有一个网络接口：收到的包不区分接口号，全部塞进
//  同一个 netif。所以官方固件做不到「一边连路由器、一边当热点」。
//
//  这个文件配合 tools/core_patch 里的 core 补丁实现并存：
//    - core 那边按接口号（0=STA, 1=AP）分发收到的包
//    - 这里负责建 AP 网卡、跑 DHCP、把网卡指针交给 core
//
//  重要约束（都是踩过的坑，别改）：
//    1. 不能用 WiFi.softAP()：它会先调 end() 复位整个芯片，把 STA 也拆了。
//       必须直接调 cyw43_arch_enable_ap_mode()。
//    2. DHCP server 的 UDP socket 必须在 udp_bind 之前绑定到 AP 网卡。
//       原版 dhcpserver 只绑默认网卡（STA），AP 客户端发的 DHCP 请求收不到，
//       表现就是「手机能搜到热点但连不上」。
//    3. 不能靠 sketch 定义同名强符号覆盖 core 的弱符号。Arduino 链接时
//       core.a 在前，弱符号一旦满足引用，sketch 里的强定义会被丢弃
//       （实测 nm 仍是 W，AP 收到的包全被扔掉）。所以这里用
//       setCYW43NetifAP() 传指针。
// ============================================================================

#pragma once

#include <Arduino.h>

// 启动 AP 热点 + DHCP server。返回 false 表示失败。
// ssid/pass 由调用方提供；pass 为 nullptr 表示开放网络。
bool apStaStartAP(const char *ssid, const char *pass);

// STA 重连。用底层 cyw43_wifi_join，不会复位芯片，AP 不受影响。
// 返回 true 表示 join 请求已接受（不代表已连上，看 WiFi.status()）。
bool apStaReconnect(const char *ssid, const char *pass);

// AP 是否已成功启动
bool apStaAPRunning();

// AP 接口的 IP（未启动时返回 0.0.0.0）
IPAddress apStaAPIP();

// 当前接入 AP 的客户端数量
int apStaClientCount();

// 诊断信息（JSON）。排查「AP 能连上但数据不通」时用。
String apStaDiag();
