#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_FILE="${SCRIPT_DIR}/uac1_soak.c"
BIN_FILE="${SCRIPT_DIR}/uac1_soak"

# デフォルト設定
DEVICE="hw:CARD=migry,DEV=0"
PERIOD="64"
PERIODS="2"
DURATION="1800"
CPU_CORE="2"
DSP_LOAD="0"
RT_PRIO="80"
ENABLE_NET_LOAD="1"
HTTP_PORT="18080"

PRESET_TMP="/tmp/migry_soak_preset.json.tmp"
PRESET_DST="/tmp/migry_soak_preset.json"
LOG_FILE="/tmp/migry_soak_$(date +%Y%m%d_%H%M%S).log"

BG_PIDS=()

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]
  --device <dev>      ALSA device (default: ${DEVICE})
  --period <frames>   Period size in frames (default: ${PERIOD})
  --periods <count>   Number of periods (default: ${PERIODS})
  --duration <sec>    Duration in seconds (default: ${DURATION})
  --cpu <core>        CPU core to pin audio thread (default: ${CPU_CORE})
  --dsp-load <iters>  Dummy multiply load per frame (default: ${DSP_LOAD})
  --rt-prio <prio>    SCHED_FIFO priority (default: ${RT_PRIO})
  --no-net-load       Disable background local HTTP/network load
  --help              Show this help
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --device)      DEVICE="$2"; shift 2 ;;
        --period)      PERIOD="$2"; shift 2 ;;
        --periods)     PERIODS="$2"; shift 2 ;;
        --duration)    DURATION="$2"; shift 2 ;;
        --cpu)         CPU_CORE="$2"; shift 2 ;;
        --dsp-load)    DSP_LOAD="$2"; shift 2 ;;
        --rt-prio)     RT_PRIO="$2"; shift 2 ;;
        --no-net-load) ENABLE_NET_LOAD="0"; shift ;;
        --help|-h)     usage; exit 0 ;;
        *)             echo "[ERR] Unknown argument: $1" >&2; usage; exit 2 ;;
    esac
done

cleanup() {
    local rc=$?
    for pid in "${BG_PIDS[@]:-}"; do
        if [[ -n "${pid}" ]] && kill -0 "${pid}" 2>/dev/null; then
            kill "${pid}" 2>/dev/null || true
            wait "${pid}" 2>/dev/null || true
        fi
    done
    rm -f "${PRESET_TMP}" "${PRESET_DST}"
    exit "${rc}"
}
trap cleanup EXIT INT TERM

echo "============================================================"
echo " migry v6.0 Step 1 - Pi ALSA Duplex Soak Test Runner"
echo "============================================================"
echo "Device=${DEVICE} Period=${PERIOD} Periods=${PERIODS} Duration=${DURATION}s CPU=${CPU_CORE} DSP-Load=${DSP_LOAD}"
echo "Log=${LOG_FILE}"
echo ""

# 1. 事前チェック: isolcpus
echo "[CHECK 1/4] isolcpus 確認..."
if [[ -r /proc/cmdline ]] && grep -q "isolcpus=" /proc/cmdline; then
    ISOL_VAL="$(tr ' ' '\n' < /proc/cmdline | grep '^isolcpus=' | head -n1)"
    echo "  OK: /proc/cmdline に ${ISOL_VAL} を検出"
elif [[ -r /sys/devices/system/cpu/isolated ]] && [[ -s /sys/devices/system/cpu/isolated ]]; then
    echo "  OK: /sys/devices/system/cpu/isolated = $(cat /sys/devices/system/cpu/isolated)"
else
    echo "  [WARN] isolcpus が設定されていません。/boot/firmware/cmdline.txt に isolcpus=2,3 の追加を推奨します。"
fi

# 2. 事前チェック: rtprio
echo "[CHECK 2/4] rtprio 権限確認..."
RT_LIMIT="$(ulimit -r 2>/dev/null || echo 0)"
if [[ "${EUID}" -eq 0 ]]; then
    echo "  OK: root 権限で実行中 (SCHED_FIFO 可)"
elif [[ "${RT_LIMIT}" == "unlimited" ]] || [[ "${RT_LIMIT}" =~ ^[0-9]+$ && "${RT_LIMIT}" -ge "${RT_PRIO}" ]]; then
    echo "  OK: ulimit -r = ${RT_LIMIT} (>= ${RT_PRIO})"
else
    echo "  [WARN] ulimit -r = ${RT_LIMIT} (< ${RT_PRIO})。/etc/security/limits.d/audio.conf の設定または sudo 実行を推奨します。"
fi

# 3. 事前チェック: 対象ALSAカード存在確認
echo "[CHECK 3/4] ALSA デバイス確認 (${DEVICE})..."
CARD_TOKEN=""
if [[ "${DEVICE}" =~ CARD=([^,]+) ]]; then
    CARD_TOKEN="${BASH_REMATCH[1]}"
elif [[ "${DEVICE}" =~ ^hw:([^,]+) ]]; then
    CARD_TOKEN="${BASH_REMATCH[1]}"
fi

if [[ -r /proc/asound/cards ]]; then
    if [[ -n "${CARD_TOKEN}" ]] && grep -qE "(^|[[:space:]\[])${CARD_TOKEN}([[:space:]\]]|:|$)" /proc/asound/cards; then
        echo "  OK: ALSA カード '${CARD_TOKEN}' を /proc/asound/cards で確認"
    else
        echo "  [ERR] ALSA カード '${CARD_TOKEN:-${DEVICE}}' が見つかりません。" >&2
        echo "  検出されているカード一覧 (/proc/asound/cards):" >&2
        cat /proc/asound/cards >&2
        exit 2
    fi
else
    echo "  [WARN] /proc/asound/cards を読み取れません。カード存在確認をスキップします。"
fi

# 4. ビルド
echo "[CHECK 4/4] uac1_soak.c ビルド..."
if ! command -v gcc >/dev/null 2>&1; then
    echo "  [ERR] gcc が見つかりません。sudo apt-get install -y build-essential libasound2-dev" >&2
    exit 2
fi
gcc -std=c99 -O2 -Wall -Wextra "${SRC_FILE}" -lasound -lm -o "${BIN_FILE}"
echo "  OK: ビルド完了 -> ${BIN_FILE}"
echo ""

# 擬似本番負荷 1: 5秒おき Atomic プリセット保存ループ (write -> fsync -> rename)
start_atomic_preset_load() {
    local seq=0
    while true; do
        seq=$((seq + 1))
        local payload
        payload="$(printf '{"preset_id":%d,"ts":%d,"mix":{"ch1":0.5,"ch2":0.5,"ch3":0.5},"fx":{"drive":0.42,"reverb":0.18}}\n' "${seq}" "$(date +%s)")"
        printf '%s' "${payload}" | dd of="${PRESET_TMP}" conv=fsync status=none
        mv -f "${PRESET_TMP}" "${PRESET_DST}"
        sleep 5
    done
}

# 擬似本番負荷 2: ローカル HTTP / ネットワーク模擬ループ
start_local_http_load() {
    if ! command -v python3 >/dev/null 2>&1; then
        echo "[LOAD] python3 未導入のためローカルHTTP負荷をスキップします。"
        return
    fi

    if command -v taskset >/dev/null 2>&1; then
        taskset -c 0 python3 -m http.server "${HTTP_PORT}" --bind 127.0.0.1 --directory /tmp >/dev/null 2>&1 &
    else
        python3 -m http.server "${HTTP_PORT}" --bind 127.0.0.1 --directory /tmp >/dev/null 2>&1 &
    fi
    BG_PIDS+=("$!")
    sleep 0.5

    (
        while true; do
            if command -v curl >/dev/null 2>&1; then
                curl -sS --max-time 2 "http://127.0.0.1:${HTTP_PORT}/" >/dev/null 2>&1 || true
            else
                python3 -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:${HTTP_PORT}/', timeout=2).read()" >/dev/null 2>&1 || true
            fi
            sleep 2
        done
    ) &
    BG_PIDS+=("$!")
    echo "[LOAD] ローカルHTTP負荷を開始 (127.0.0.1:${HTTP_PORT}, 2秒周期)"
}

echo "[LOAD] Atomic プリセット保存負荷を開始 (${PRESET_TMP} -> fsync -> rename, 5秒周期)"
if command -v taskset >/dev/null 2>&1; then
    taskset -c 0 bash -c '
        tmp="$1"; dst="$2"; seq=0
        while true; do
            seq=$((seq + 1))
            printf "{\"preset_id\":%d,\"ts\":%d,\"mix\":{\"ch1\":0.5,\"ch2\":0.5,\"ch3\":0.5}}\n" "$seq" "$(date +%s)" \
                | dd of="$tmp" conv=fsync status=none
            mv -f "$tmp" "$dst"
            sleep 5
        done
    ' _ "${PRESET_TMP}" "${PRESET_DST}" &
else
    start_atomic_preset_load &
fi
BG_PIDS+=("$!")

if [[ "${ENABLE_NET_LOAD}" == "1" ]]; then
    start_local_http_load
fi

echo ""
echo "[RUN] 30分耐久テストを開始します..."
set +e
"${BIN_FILE}" \
    --device "${DEVICE}" \
    --period "${PERIOD}" \
    --periods "${PERIODS}" \
    --duration "${DURATION}" \
    --cpu "${CPU_CORE}" \
    --dsp-load "${DSP_LOAD}" \
    --rt-prio "${RT_PRIO}" | tee "${LOG_FILE}"
TEST_RC="${PIPESTATUS[0]}"
set -e

STATUS_VAL="$(grep -E '^STATUS=' "${LOG_FILE}" | tail -n1 | cut -d= -f2 || echo "UNKNOWN")"
CAP_XRUN="$(grep -E '^CAP_XRUN=' "${LOG_FILE}" | tail -n1 | cut -d= -f2 || echo "N/A")"
PLAY_XRUN="$(grep -E '^PLAY_XRUN=' "${LOG_FILE}" | tail -n1 | cut -d= -f2 || echo "N/A")"
TOTAL_XRUN="$(grep -E '^TOTAL_XRUN=' "${LOG_FILE}" | tail -n1 | cut -d= -f2 || echo "N/A")"
AVG_US="$(grep -E '^AVG_LOOP_US=' "${LOG_FILE}" | tail -n1 | cut -d= -f2 || echo "N/A")"
MAX_US="$(grep -E '^MAX_LOOP_US=' "${LOG_FILE}" | tail -n1 | cut -d= -f2 || echo "N/A")"

echo ""
echo "============================================================"
echo " 最終サマリ (migry v6.0 Step 1 Soak Test)"
echo "------------------------------------------------------------"
echo "  判定           : ${STATUS_VAL} (exit=${TEST_RC})"
echo "  XRUN数         : Total=${TOTAL_XRUN} (Capture=${CAP_XRUN}, Playback=${PLAY_XRUN})"
echo "  最大ループ時間 : ${MAX_US} us"
echo "  平均ループ時間 : ${AVG_US} us"
echo "  ログファイル   : ${LOG_FILE}"
echo "============================================================"

exit "${TEST_RC}"
