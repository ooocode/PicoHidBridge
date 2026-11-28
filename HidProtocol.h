// ============================================================================
//  Pico HID 桥 —— WiFi 收指令，蓝牙发键盘/鼠标
//  硬件：Raspberry Pi Pico W 或 Pico 2 W（必须有 CYW43439 无线芯片）
//  环境：arduino-pico core 4.x，Tools → IP/Bluetooth Stack 选 "IPv4 + Bluetooth"
// ============================================================================
#pragma once

#include <Arduino.h>

// ---------------------------------------------------------------------------
// 单条指令执行结果的载体。解析层只填这个结构，不碰任何硬件。
// 这样同一份解析逻辑可以同时服务于：WiFi/HTTP 通道、USB 串口调试通道。
// ---------------------------------------------------------------------------
struct HidAction {
  enum Kind : uint8_t {
    NONE = 0,
    KEY_TAP,        // 按下 + 延时 + 抬起
    KEY_DOWN,       // 只按下
    KEY_UP,         // 只抬起
    KEY_COMBO,      // 修饰键 + 主键
    MOUSE_CLICK,    // 单击
    MOUSE_DOUBLE,   // 双击
    MOUSE_DOWN,
    MOUSE_UP,
    MOUSE_MOVE,
    MOUSE_WHEEL,
    TEXT,
    RELEASE_ALL,
    PING,
    HELP,
    STATUS,
    WIFI_SCAN,
  };

  Kind    kind   = NONE;
  uint8_t key    = 0;         // HID 键值（可被 Keyboard.press 直接吃下）
  uint8_t mods[4];            // 组合键的修饰键，按按下顺序
  uint8_t modCount = 0;
  int16_t dx = 0, dy = 0;     // 鼠标相对位移
  int8_t  wheel = 0;          // 滚轮格数
  uint8_t button = 0;         // MOUSE_LEFT / MOUSE_RIGHT / MOUSE_MIDDLE
  bool    forceRescan = false;// WIFI:SCAN:FORCE —— 丢弃缓存重扫
  const char *text = nullptr; // TEXT 的内容（指向调用方的缓冲区）
  const char *err  = nullptr; // 非空表示解析失败，内容是原因
};

// 解析一条指令。成功时 out.kind != NONE 且 out.err == nullptr。
// textOut 用来存放 TEXT 指令的正文，调用方负责保证其生命周期。
void parseCommand(const char *line, HidAction &out, char *textOut, size_t textCap);

// 把常见键名翻译成 HID 键值。失败返回 false。
bool lookupKeyName(const char *name, uint8_t &out);
