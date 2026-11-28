#!/usr/bin/env bash
# ============================================================================
#  pico.sh —— 通过 HTTP 驱动 Pico HID 桥
#
#  设备是插在被控电脑上的 Pico W（或 Pico 2 W），对外提供 HTTP 接口，
#  收到的指令会变成真实的键盘/鼠标动作。
#
#  用法：
#    pico.sh                       找设备并显示状态
#    pico.sh status                同上
#    pico.sh key A                 按一下 A
#    pico.sh key CTRL+S            组合键
#    pico.sh keydown W             按住 W
#    pico.sh keyup W               松开 W
#    pico.sh click                左键单击
#    pico.sh rclick               右键单击
#    pico.sh dclick               双击
#    pico.sh move 200 -50         相对移动
#    pico.sh wheel 3              滚轮
#    pico.sh text "hello world"   输入文本
#    pico.sh scan                 扫描 WiFi
#    pico.sh raw "KEY:A"          发原始指令
#    pico.sh cmd                  显示可用的原始指令
#
#  设备地址查找顺序：
#    1. 环境变量 PICO_HID_URL
#    2. 缓存文件 ~/.pico-hid-url
#    3. 自动发现（ARP 表 → 逐个探测 /status）
# ============================================================================
set -uo pipefail

CACHE="${HOME:-/tmp}/.pico-hid-url"

# ── 找设备 ──────────────────────────────────────────────────────────────────
resolve_url() {
    if [ -n "${PICO_HID_URL:-}" ]; then
        echo "${PICO_HID_URL%/}"
        return 0
    fi
    if [ -f "$CACHE" ]; then
        local cached
        cached=$(cat "$CACHE" 2>/dev/null)
        if [ -n "$cached" ] && curl -sS -m 2 "${cached%/}/status" >/dev/null 2>&1; then
            echo "${cached%/}"
            return 0
        fi
        rm -f "$CACHE"
    fi

    # 自动发现：先看 ARP 表，再按子网兜底扫描
    local found
    found=$(powershell -NoProfile -Command '
        $cands = (arp -a) | Select-String "(\d+\.\d+\.\d+\.\d+)" |
                 ForEach-Object { $_.Matches[0].Groups[1].Value } |
                 Where-Object { $_ -match "^\d+\.\d+\.\d+\.\d+$" -and $_ -notmatch "^127\.|^224\.|^255\." } |
                 Sort-Object -Unique
        foreach ($ip in $cands) {
            try {
                $r = Invoke-RestMethod -Uri "http://$ip/status" -TimeoutSec 1 -ErrorAction Stop
                if ($r.PSObject.Properties.Name -contains "uptime_ms") { Write-Output $ip; break }
            } catch { }
        }
    ' 2>/dev/null | tr -d '\r' | head -1)

    if [ -n "$found" ]; then
        local url="http://$found"
        echo "$url" > "$CACHE"
        echo "$url"
        return 0
    fi
    return 1
}

URL=$(resolve_url)
if [ -z "$URL" ]; then
    echo "找不到 Pico HID 设备。" >&2
    echo "  - 设备是否通电并连上同一个 WiFi？" >&2
    echo "  - 或手动指定：export PICO_HID_URL=http://192.168.1.95" >&2
    exit 1
fi

# ── 发指令 ──────────────────────────────────────────────────────────────────
send() {
    local line="$1"
    local resp
    resp=$(curl -sS -m 10 -G "$URL/cmd" --data-urlencode "line=$line" 2>&1)
    local rc=$?
    if [ $rc -ne 0 ]; then
        echo "请求失败 (curl rc=$rc): $resp" >&2
        return 1
    fi
    case "$resp" in
        *'"ok":true'*)  echo "OK" ;;
        *)              echo "$resp" >&2; return 1 ;;
    esac
}

jq_or_raw() {
    if command -v jq >/dev/null 2>&1; then jq "$@"; else cat; fi
}

# ── 分发 ────────────────────────────────────────────────────────────────────
cmd="${1:-status}"
shift || true

case "$cmd" in
    status)
        curl -sS -m 6 "$URL/status" | jq_or_raw .
        ;;

    key)
        [ $# -ge 1 ] || { echo "用法: pico.sh key <键名>" >&2; exit 1; }
        send "KEY:$*"
        ;;

    keydown)
        [ $# -ge 1 ] || { echo "用法: pico.sh keydown <键名>" >&2; exit 1; }
        send "KEYDOWN:$*"
        ;;

    keyup)
        [ $# -ge 1 ] || { echo "用法: pico.sh keyup <键名>" >&2; exit 1; }
        send "KEYUP:$*"
        ;;

    click)   send "MOUSE:LEFT_CLICK" ;;
    rclick)  send "MOUSE:RIGHT_CLICK" ;;
    mclick)  send "MOUSE:MIDDLE_CLICK" ;;
    dclick)  send "MOUSE:DOUBLE_CLICK" ;;
    down)    send "MOUSE:LEFT_DOWN" ;;
    up)      send "MOUSE:LEFT_UP" ;;

    move)
        [ $# -ge 2 ] || { echo "用法: pico.sh move <dx> <dy>" >&2; exit 1; }
        send "MOUSE:MOVE:$1,$2"
        ;;

    wheel)
        [ $# -ge 1 ] || { echo "用法: pico.sh wheel <n>" >&2; exit 1; }
        send "MOUSE:WHEEL:$1"
        ;;

    text)
        [ $# -ge 1 ] || { echo "用法: pico.sh text <文本>" >&2; exit 1; }
        send "TEXT:$*"
        ;;

    scan)
        # 扫描是异步的：先发起，再轮询，直到拿到结果
        curl -sS -m 8 "$URL/scan?force=1" >/dev/null 2>&1
        for _ in $(seq 1 20); do
            sleep 0.3
            body=$(curl -sS -m 8 "$URL/scan" 2>/dev/null)
            if echo "$body" | grep -q '"scanning":false'; then
                if command -v jq >/dev/null 2>&1; then
                    echo "$body" | jq -r '.nets[] | "\(.rssi)dBm\t\(if .ssid == "" then "(hidden)" else .ssid end)"'
                else
                    echo "$body"
                fi
                exit 0
            fi
        done
        echo "扫描超时" >&2
        exit 1
        ;;

    release)
        send "RELEASE_ALL"
        ;;

    raw)
        [ $# -ge 1 ] || { echo "用法: pico.sh raw \"<指令>\"" >&2; exit 1; }
        send "$*"
        ;;

    cmd|help|-h|--help)
        cat <<'HELP'
可用命令：
  pico.sh status            查设备状态（模式/SSID/IP/信号）
  pico.sh key <键>          按一下，如 key A / key ENTER / key CTRL+S
  pico.sh keydown <键>      按住不放
  pico.sh keyup <键>        松开
  pico.sh click/rclick/mclick/dclick   鼠标单击/右击/中键/双击
  pico.sh down/up           左键按下/抬起
  pico.sh move <dx> <dy>    鼠标相对移动
  pico.sh wheel <n>         滚轮（正上负下）
  pico.sh text <文本>       输入文本
  pico.sh scan              扫描 WiFi
  pico.sh release           松开所有键（急停）
  pico.sh raw "<指令>"      发原始指令

原始指令表见 README，或访问 http://<ip>/ 查看。
HELP
        ;;

    *)
        echo "未知命令: $cmd（试试 pico.sh help）" >&2
        exit 1
        ;;
esac
