---
name: pico-hid-bridge
description: Use when controlling a remote keyboard or mouse over the network through a Pico HID bridge device — pressing keys, moving the mouse, typing text, or scanning WiFi — or when a request to that device's HTTP API returns "empty command", an empty nets list, or cannot locate the device IP.
---

# Pico HID 桥：用 HTTP 驱动远程键鼠

## 这是什么

一台 Raspberry Pi Pico W 插在被控电脑的 USB 口上，被识别成标准 HID 键盘鼠标。
指令走 WiFi/HTTP 进来。所以「发指令的机器」和「被控电脑」可以是两台不同的机器。

```
你 ——HTTP——> Pico W ——USB HID——> 被控电脑
              (WiFi 收指令)        (Pico 插在这里)
```

## 快速开始

同目录下的 `pico.sh` 处理了找设备、编码、轮询：

```bash
P=./claude-skill/pico.sh        # 在项目根目录下运行
# 或装到全局后：P=~/.claude/skills/pico-hid-bridge/pico.sh

$P status                    # 找设备 + 查状态
$P key A                     # 按一下 A
$P key CTRL+S                # 组合键
$P move 200 -50              # 鼠标相对移动
$P text "hello world"        # 输入文本
$P scan                      # 扫描 WiFi
$P release                   # 急停：松开所有键
```

设备 IP 变了也不用手动改 —— 脚本会缓存在 `~/.pico-hid-url`，缓存失效时自动重新发现。
也可以显式指定：`export PICO_HID_URL=http://192.168.1.95`

装了 `jq` 时 `status`/`scan` 会输出格式化结果；没装则输出原始 JSON，两者都可用。

## 直接调 HTTP

不想用脚本时的裸 curl 写法。

### 执行指令

```bash
# GET（推荐，最不容易错）
curl -s "http://<ip>/cmd?line=KEY:A"

# 指令里有空格或特殊字符时，必须 URL 编码
curl -s -G "http://<ip>/cmd" --data-urlencode "line=TEXT:hello world"

# POST 必须声明 text/plain，否则固件读不到 body
curl -s -X POST -H "Content-Type: text/plain" \
     --data-binary "KEY:A" "http://<ip>/cmd"
```

> ⚠ **POST 不声明 `Content-Type: text/plain` 会返回 `{"ok":false,"err":"empty command"}`。**
> 这是最常踩的坑 —— curl 的 `-d` 默认发 `application/x-www-form-urlencoded`，
> 固件只认 `text/plain` 的裸 body。用 GET 就没有这个问题。

返回：`{"ok":true,"msg":"OK"}` 或 `{"ok":false,"err":"..."}`。

### 其它接口

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/status` | `{"ap","ssid","ip","rssi","clients","uptime_ms"}` |
| GET | `/scan?start=1` | 需要结果：有缓存就复用，没有才扫 |
| GET | `/scan?force=1` | 丢弃缓存强制重扫 |
| GET | `/cmd?line=<指令>` | 执行一条指令 |
| GET | `/` | 浏览器操作页 |

## 指令表

### 键盘

| 指令 | 说明 |
|---|---|
| `KEY:A` | 任意可打印 ASCII 字符 |
| `KEY:ENTER` `KEY:ESC` `KEY:TAB` `KEY:SPACE` `KEY:BACKSPACE` `KEY:DELETE` | |
| `KEY:UP` `KEY:DOWN` `KEY:LEFT` `KEY:RIGHT` | 方向键 |
| `KEY:HOME` `KEY:END` `KEY:PAGEUP` `KEY:PAGEDOWN` `KEY:INSERT` | |
| `KEY:F1` … `KEY:F12` | 功能键 |
| `KEY:CTRL+S` | 组合键，修饰键可叠加：`CTRL` `SHIFT` `ALT` `GUI` |
| `KEY:CTRL+SHIFT+ESC` | 最多 4 个修饰键 |
| `KEYDOWN:W` | 按下不松（走位、长按） |
| `KEYUP:W` | 松开 |

### 鼠标

| 指令 | 说明 |
|---|---|
| `MOUSE:LEFT_CLICK` `RIGHT_CLICK` `MIDDLE_CLICK` | 单击 |
| `MOUSE:DOUBLE_CLICK` | 双击 |
| `MOUSE:LEFT_DOWN` / `LEFT_UP` | 按下/抬起（拖拽） |
| `MOUSE:RIGHT_DOWN` / `RIGHT_UP` / `MIDDLE_DOWN` / `MIDDLE_UP` | 同上 |
| `MOUSE:MOVE:<dx>,<dy>` | 相对移动，任意像素（自动拆成多份 ±127） |
| `MOUSE:WHEEL:<n>` | 滚轮，正上负下 |

### 其它

| 指令 | 说明 |
|---|---|
| `TEXT:<文本>` | 逐字符输入 |
| `RELEASE_ALL` | **急停**，松开所有按键 |
| `STATUS` | 查网络状态 |
| `WIFI:SCAN` / `WIFI:SCAN:FORCE` | 扫描 WiFi（异步，发两次取结果） |
| `PING` | 返回 `pong` |

## 找设备 IP

固件**不注册 mDNS，没有主机名**，只能靠网络探测。按代价从低到高：

**1. 看 ARP 表**（最快，秒级）

```bash
# Windows
powershell -NoProfile -Command "arp -a | Select-String '28-cd-c1|2c-cf-67'"

# Linux / macOS
arp -an | grep -i '28:cd:c1\|2c:cf:67'
```

`28:CD:C1` 和 `2C:CF:67` 是 Raspberry Pi 的 OUI。找到 IP 后确认：

```bash
curl -s "http://<ip>/status"
```

返回里有 `uptime_ms` 字段就是它。

**2. 从设备 USB 端查**（Pico 插在这台机器上时）

```bash
arduino-cli board list        # 看 COM 口
```

设备管理器里 `VID_2E8A` 就是 Raspberry Pi。

**3. 全子网扫描**（兜底，慢，30 秒左右）

```bash
for i in $(seq 1 254); do
  curl -s -m 0.5 "http://192.168.1.$i/status" 2>/dev/null | grep -q uptime_ms && echo "192.168.1.$i"
done
```

## 常见错误

| 症状 | 原因 | 修法 |
|---|---|---|
| `{"ok":false,"err":"empty command"}` | POST 没带 `Content-Type: text/plain` | 加 header，或改用 GET |
| `{"ok":false,"err":"ERR unknown command"}` | 指令拼错，或命令和参数之间用了空格 | 检查 `KEY:A` 里的冒号 |
| `/scan` 返回 `nets:[]` 且 `scanning:true` | 扫描是异步的，还没跑完 | 隔 300ms 轮询，实测约 **2 秒**完成 |
| `/scan` 返回旧列表 | 用了 `start=1`，它复用缓存 | 想拿最新用 `force=1` |
| 连不上设备 | IP 变了 | 见「找设备 IP」 |
| 指令成功但电脑没反应 | Pico 没插在被控电脑上，或插错了机器 | 确认 Pico 的 USB 接在哪台机器 |

## 注意事项

- **`{"ok":true}` 只表示指令已下发，不代表操作生效。** 设备不知道被控电脑的焦点在哪 ——
  `TEXT:hello` 可能打进了记事本，也可能打到了没激活的窗口。要确证效果，只能看被控电脑的屏幕。
- **无鉴权**：同一局域网内谁都能发指令。不要把这个端口暴露到公网。
- **单连接**：固件是阻塞式 WebServer，同一时刻只处理一个请求，别并发轰炸。
- **同一网络**：发指令的机器和被控电脑必须在同一个局域网里（或者路由可达）。
- **`TEXT:` 只支持 ASCII**，中文输入不了（HID 键盘布局表决定的）。
- **拖拽要配对**：`MOUSE:LEFT_DOWN` 之后必须 `LEFT_UP`，否则鼠标一直按着。
  拿不准时用 `RELEASE_ALL` 兜底。
