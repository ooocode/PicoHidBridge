# Pico HID Bridge

把一块 **Raspberry Pi Pico W**（RP2040）变成一台**能远程控制的键盘+鼠标**：

```
局域网任意机器  ──HTTP──>  Pico W  ──USB HID──>  被控电脑
                  WiFi                       （Pico 插在这台上）
```

Pico 用 USB 插在被控电脑上，被识别成标准 HID 键鼠，不需要装驱动、不需要配对。
指令通过 WiFi 走 HTTP 进来，所以发送指令的机器跟被控电脑可以是两台不同的机器。

## 为什么不是蓝牙

Pico 的 USB 口如果既当 HID 输出、又要在同一根线上收指令，做不到。
蓝牙能解决这个问题，但 Windows 配对 HID 设备容易出各种驱动问题，且 Pico W 的
蓝牙和 WiFi 共用同一颗 CYW43439 芯片，共存时吞吐会互相影响。

WiFi + USB HID 的组合更稳：HID 走 USB 对主机来说就是个普通键鼠，
WiFi 只负责传指令，两者物理隔离。

## 硬件

| 项目 | 要求 |
|---|---|
| 板子 | **Pico W**（RP2040 + CYW43439）。普通 Pico 无 WiFi，跑不了 |
| | Pico 2 W（RP2350）也能跑，编译时板型换成 `rpipico2w` 即可 |
| 连接 | Pico 的 USB 口 → 被控电脑的 USB 口（供电 + HID） |
| 网络 | 2.4GHz WiFi（CYW43439 不支持 5GHz） |

**怎么确认自己手上是哪块**：设备管理器里看 USB 设备，
`VID_2E8A&PID_F00A` 是 Pico W，`PID_F00F` 是 Pico 2 W。

## 编译

需要 **arduino-pico core 4.x**（3.3.x 不支持这套 API）。

### 最简单的做法：双击 build.bat

`tools\arduino-cli.exe` 已经放在项目里，不需要另外安装。

| 命令 | 作用 |
|---|---|
| `build.bat` | 编译 + 烧录（自动检测 COM 口） |
| `build.bat compile` | 只编译，不烧录 |
| `build.bat COM7` | 烧录到指定端口 |
| `build.bat -h` | 帮助 |

按 Pico 2 W 编译：先 `set PICO_BOARD=2w` 再运行 `build.bat`。

### 手动命令行

本机已验证的配置（Pico W）：

```bash
arduino-cli compile \
  --fqbn "rp2040:rp2040:rpipicow:usbstack=picosdk,ipbtstack=ipv4only,flash=2097152_0" \
  PicoHidBridge
```

Pico 2 W 换成 `rpipico2w` + `flash=4194304_0`。

关键选项：

| 选项 | 值 | 说明 |
|---|---|---|
| USB Stack | **Pico SDK** | ⚠ 不能选 Adafruit TinyUSB，`Keyboard`/`Mouse` 与其互斥 |
| IP/Bluetooth Stack | **IPv4 Only** | 不需要蓝牙，选这个最省资源 |
| Flash Size | 2MB (no FS) | Pico W 是 2MB；Pico 2 W 选 4MB |

实测占用（Pico W 2MB）：**395KB flash (18%) / 73KB RAM (27%)**。
Pico 2 W（4MB）：**389KB flash (9%) / 74KB RAM (14%)**。

## 配网

**AP 常开**：设备上电后热点一直都在，不管 STA 有没有连上、连不连得上。
这样现场换场地时，手机总能连上去改配置。

1. 连热点 `PicoHID-XXXX`（XXXX 是芯片 ID 后四位），密码 `pico12345`
2. 浏览器打开 <http://192.168.42.1/>
3. 点 **扫描附近 WiFi** 从列表里点选（也可以手输）
4. 填密码，保存后设备自动重启并连接

配置存在 flash 的 EEPROM 模拟区，重启不丢。

### 两个接口同时可用

| 接口 | 地址 | 说明 |
|---|---|---|
| AP（热点） | `192.168.42.1` | 固定信道 6，DHCP 自动分配 192.168.42.16~ |
| STA（路由器） | 由路由器分配 | 连上后可用 |

两者可以同时访问，互不影响。同样地，**STA 连不上时 AP 照样能用**，
这正是现场配网最需要的：配错了、密码填错了，还能连回去改。

### 需要 core 补丁

arduino-pico 官方 core 假设只有一个网络接口（收到的包不区分接口号，
全塞进同一个 netif），所以原生做不到 AP+STA 并存。本项目带了一个 core 补丁。

**不用管它。** `build.bat` 每次编译前会自动检查并打补丁：

```
=== Prepare core ===
[OK] core already patched
```

或者第一次时会显示：

```
=== Prepare core ===
[1/3] backing up original core file...
[2/3] applying patch...
[3/3] verifying...
[DONE] core patched. AP+STA is ready.
```

升级 arduino-pico 后补丁会丢，但下次 `build.bat` 会自动重新打上。

只有在想手动处理时才需要：
`tools\core_patch\apply_core_patch.bat status` 查看状态，
`... revert` 还原成官方原版。

没打补丁时固件仍能编译运行，但只有 STA，热点不会出现
（`/diag` 里 `itf_state` 会是 1 而不是 3）。

### 关于扫描

扫描在 **Core 1** 上执行，不会卡住 Core 0 的网页服务。实测（Pico W / core 4.7.1）：

| 项目 | 实测值 |
|---|---|
| 扫描耗时 | 约 550ms |
| AP 模式下能否扫 | **能**，一次扫到 11~13 个 |
| 扫描时热点会不会掉 | **不会**，IP 不变，手机不掉线 |

所以点扫描时页面会正常响应，进度靠前端轮询 `/scan` 拿。扫描结果只在内存里，
掉电不保存。

### 重新配网

因为 AP 常开，**最简单的做法是直接连热点改**：

- 连 `PicoHID-XXXX` → 打开 `http://192.168.42.1/` → 重填
- 已连 STA 时也可以走 `http://<pico-ip>/config`

其他方式：
- 上电时按住 **BOOT 键**（GPIO 15）再插入 USB → 跳过 STA，只留 AP
- 浏览器访问 `http://<pico-ip>/reset` 清除配置

> ⚠ **BOOT 键必须配 `INPUT_PULLUP`**。GPIO 悬空时 `digitalRead` 读到的是随机值，
> 若恰好读到 LOW 就会让每次开机都强制进 AP 模式，配置写了也连不上。
> 这个坑踩过：症状是网页点"保存并重启"后回到 AP 热点，路由器上看不到设备。

## 使用方法

启动后串口会打印 Pico 的 IP，例如：

```
WiFi connected: MyHome  -> http://192.168.1.42/
```

之后用任意方式发指令：

```bash
# GET（最方便，浏览器地址栏也能用）
curl "http://192.168.1.42/cmd?line=KEY:A"

# POST
curl -X POST -d "MOUSE:MOVE:300,0" http://192.168.1.42/cmd

# 查状态
curl http://192.168.1.42/status
```

返回 `{"ok":true}` 或 `{"ok":false,"err":"..."}`。

浏览器直接打开 `http://192.168.1.42/` 有个小页面可以敲指令。

## 指令表

每条指令一行，大小写不敏感，前后空格忽略。

### 键盘

| 指令 | 说明 |
|---|---|
| `KEY:A` | 按一下 A（任意可打印 ASCII 字符都行） |
| `KEY:ENTER` | 回车 |
| `KEY:ESC` / `KEY:TAB` / `KEY:SPACE` / `KEY:BACKSPACE` / `KEY:DELETE` | |
| `KEY:UP` / `DOWN` / `LEFT` / `RIGHT` | 方向键 |
| `KEY:HOME` / `END` / `PAGEUP` / `PAGEDOWN` / `INSERT` | |
| `KEY:F1` … `KEY:F12` | 功能键 |
| `KEY:CTRL+S` | 组合键，修饰键可叠：`CTRL` / `SHIFT` / `ALT` / `GUI` |
| `KEY:CTRL+SHIFT+ESC` | 三个修饰键也行 |
| `KEYDOWN:W` | 只按下不抬起（长按走位） |
| `KEYUP:W` | 抬起 |

### 鼠标

| 指令 | 说明 |
|---|---|
| `MOUSE:LEFT_CLICK` / `RIGHT_CLICK` / `MIDDLE_CLICK` | 单击 |
| `MOUSE:DOUBLE_CLICK` | 双击 |
| `MOUSE:LEFT_DOWN` / `LEFT_UP` | 按下/抬起（拖拽用） |
| `MOUSE:RIGHT_DOWN` / `RIGHT_UP` / `MIDDLE_DOWN` / `MIDDLE_UP` | 同上 |
| `MOUSE:MOVE:50,30` | 相对移动：右 50 下 30（任意像素，自动分段） |
| `MOUSE:WHEEL:3` | 滚轮，正数向上，负数向下 |

### 其它

| 指令 | 说明 |
|---|---|
| `TEXT:hello world` | 逐字符输入一段文本 |
| `RELEASE_ALL` | **急停**：松开全部按键和鼠标按钮 |
| `STATUS` | 查网络状态：模式、SSID、IP、信号强度、运行时长 |
| `WIFI:SCAN` | 扫描附近 WiFi（结果在 Core 1 异步跑，发两次取结果） |
| `PING` | 返回 `pong`，测链路 |
| `HELP` | 列出全部指令 |

### 板载灯

每成功执行一条**动到键鼠**的指令，板载灯亮 20ms 闪一下 —— 这是「指令确实到达
板子」的肉眼确认。`PING` / `STATUS` / `HELP` / `WIFI:SCAN` 这类不碰键鼠的指令
不闪；解析失败也不闪。

两次亮灯之间强制熄 30ms，所以连续发指令时看到的是约 20Hz 的明确闪烁，不会
糊成一片长亮。点灯不引入任何 `delay()`，灭灯由 `loop()` 到点完成，不会拖慢
键鼠动作的时序。

时长在 [PicoHidBridge.ino](PicoHidBridge.ino) 顶部的 `LED_ON_MS` / `LED_OFF_MS`
里调。

Pico W / Pico 2 W 的板载灯挂在无线芯片上（`LED_BUILTIN` = 64，走
`cyw43_arch_gpio_put`），不受 GPIO 限制；普通 Pico 会自动落到 GPIO 25。

## HTTP 接口

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/cmd?line=<指令>` | 执行一条指令 |
| POST | `/cmd` | body 为一条指令（`text/plain`） |
| GET | `/status` | JSON：AP/STA 双接口状态、SSID、IP、RSSI、客户端数、运行时长 |
| GET | `/scan?start=1` | 发起扫描（幂等，已在扫则忽略） |
| GET | `/scan` | 读扫描结果：`{"scanning":bool,"nets":[{"ssid","rssi","enc"}]}` |
| GET | `/` 或 `/config` | 配网表单（任何模式下都是） |
| GET | `/ui` | 指令输入页 |
| POST | `/save` | 配网表单提交 |
| GET | `/reset` | 清除 WiFi 配置并重启 |
| GET | `/diag` | 诊断：AP 网卡状态、信道、收包计数（排障用） |

> `/status` 返回的字段：`ap_running` `ap_ip` `sta_up` `ssid` `ip` `rssi`
> `clients` `uptime_ms`。AP 和 STA 可以同时为真。

扫描是异步的：`scanning=true` 表示 Core 1 还在跑，过 300ms 再请求一次即可。

## HTTP 之外的备用通道

Pico 的 USB 口同时暴露 CDC 串口（115200，波特率随意）。
插上后开个串口终端，直接敲同样的指令就能生效，方便调试。
HID 和 CDC 在 Pico SDK 栈上可以共存。

> ⚠ **必须开启 DTR**，否则固件收不到任何数据，发出去的指令也全无回应。
> 这是 Pico SDK USB 栈的行为：主机不拉 DTR，固件就认为串口没被打开。
> PuTTY、Arduino 串口监视器默认会开 DTR；自己写脚本时要显式设置，
> 例如 PowerShell 里 `$port.DtrEnable = $true`（在 `Open()` 之前）。

不需要 WiFi 也能用这条通道 —— 隔离环境或还没配网时可以直接靠它驱动键鼠。

## 用 Claude Code 控制设备

`claude-skill/` 是一个现成的 Claude Code skill，让 AI 助手直接驱动这个设备。

```bash
./claude-skill/pico.sh status      # 找设备 + 查状态
./claude-skill/pico.sh key CTRL+S  # 按组合键
./claude-skill/pico.sh move 200 0  # 鼠标移动
./claude-skill/pico.sh scan        # 扫 WiFi
```

脚本会自己找设备 IP（缓存到 `~/.pico-hid-url`，失效时用 ARP 表重新发现）。

装到全局让所有项目可用：

```bash
cp -r claude-skill ~/.claude/skills/pico-hid-bridge
```

`SKILL.md` 里有完整的接口说明、指令表和错误排查。

## 已知限制

- **只能 2.4GHz WiFi**，CYW43439 不支持 5GHz
- **HTTP 无鉴权**：同一局域网内任何机器都能发指令。不要把 Pico 的端口暴露到公网
- **单连接**：`WebServer` 是阻塞式处理，同一时刻只处理一个请求
- **鼠标移动是相对坐标**：需要绝对定位（把鼠标挪到屏幕某点）得换 `MouseAbsolute`，
  但它和 `Mouse` 抢同一个 HID 接口，二选一

## 代码结构

| 文件 | 职责 |
|---|---|
| `PicoHidBridge.ino` | WiFi 配网、HTTP 服务、把解析结果落到 USB HID |
| `HidProtocol.h` / `.cpp` | 指令解析，**不依赖任何硬件**，可在 PC 上单元测试 |
| `test/` | 解析层单元测试 + 突变验证 |

协议层与执行层分开，是因为解析逻辑最容易出 bug 却不方便在真机上调试。

### 单元测试

```bash
test\run_tests.bat          # 编译并运行（126 个用例）
test\run_tests.bat mut      # 额外跑突变验证（约 1 分钟）
```

只需 Visual Studio 2022+ 的 C++ 工具链，不必装 Arduino IDE。
`test/shim/Arduino.h` 是给 PC 端准备的最小替身，固件构建不会用到它。

覆盖范围：README 里承诺的每一条指令、修饰键组合与别名、`TEXT` 的缓冲区边界、
`MOUSE:WHEEL` 的 ±100 裁剪、畸形与超长输入，以及"复用同一个 `HidAction` 时
字段必须归零"这类跨指令契约。

**突变验证**（`test/mutation_check.py`）会往 `HidProtocol.cpp` 里逐条注入已知
bug，确认测试确实变红。测试全绿只证明代码通过了测试，不证明测试能抓 bug；
突变全部被捕获才说明断言有效。当前 13 条突变全部被捕获。

### 开发中被测试抓到的真实缺陷

写测试时发现并修复了两处解析层缺陷，均已加回归测试：

- `KEY:ENTER+X` 曾被静默截断成 `KEY:ENTER` —— 非修饰键后面的 `+xxx` 被丢弃，
  按下的键凭空改变。现在返回 `unknown key`。
- `parseCommand` 复用同一个 `HidAction` 时，`dx` / `dy` / `wheel` / `button`
  会残留上一条的值。现在进入解析时全部字段归零。

### 双核分工

RP2040 有两个 Cortex-M0+ 核，arduino-pico 用 `setup1()` / `loop1()` 支持第二个核。

| 核 | 职责 |
|---|---|
| Core 0（`setup`/`loop`） | `WebServer`、串口指令、USB HID 输出 |
| Core 1（`setup1`/`loop1`） | **只**跑 WiFi 扫描 |

为什么要把扫描单独拎出来：`scanNetworks()` 是阻塞调用（实测 550ms），
留在 Core 0 会让网页服务停摆。挪到 Core 1 后，扫描期间页面照常响应。

两个核之间用 `mutex_t`（RP2040 硬件自旋锁）保护共享的扫描结果结构，
Core 1 写、Core 0 读，请求用递增序号配对，避免重复扫描和读到半成品。
