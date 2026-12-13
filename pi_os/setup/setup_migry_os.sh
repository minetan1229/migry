#!/usr/bin/env bash
# =============================================================================
# migry v6.0 — Raspberry Pi 4B OS 基盤セットアップスクリプト (Step 3)
# 対象 OS : Raspberry Pi OS Lite 64-bit (Bookworm 以降, systemd + NetworkManager)
# 設計方針: 冪等設計 / --dry-run 対応 / overlayfs は --enable-overlay 明示時のみ
# =============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# デフォルト設定
DRY_RUN=0
ENABLE_OVERLAY=0
INIT_DATA_ONLY=0
DATA_DIR="/data"
AP_CON_NAME="migry-ap"
AP_SSID="migry-ap"
AP_PSK="migryv600"
AP_IP_CIDR="192.168.4.1/24"
HOSTNAME_TARGET="migry"
TARGET_USER="${SUDO_USER:-pi}"

# -----------------------------------------------------------------------------
# ヘルプ・引数パース
# -----------------------------------------------------------------------------
usage() {
    cat <<'EOF'
Usage: sudo ./setup_migry_os.sh [OPTIONS]

migry v6.0 用の Raspberry Pi 4B (64-bit Raspberry Pi OS Lite) OS基盤を構築します。
何度実行しても安全な冪等設計です。デフォルトでは overlayfs は有効化しません。

Options:
  --dry-run            システムを変更せず、実行予定の操作のみ表示
  --enable-overlay     本番ロック: overlayfs (OS Read-Only化) を有効化
  --init-data-only     /data 初期ディレクトリと JSON のみ生成（検証用）
  --data-dir <PATH>    データディレクトリ先 (既定: /data)
  --ap-ssid <SSID>     Wi-Fi AP の SSID (既定: migry-ap)
  --ap-psk <PSK>       Wi-Fi AP の WPA2 パスフレーズ (8文字以上, 既定: migryv600)
  --user <USERNAME>    audio/dialout/gpio グループに追加するユーザ (既定: SUDO_USER または pi)
  -h, --help           このヘルプを表示
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --enable-overlay)
            ENABLE_OVERLAY=1
            shift
            ;;
        --init-data-only)
            INIT_DATA_ONLY=1
            shift
            ;;
        --data-dir)
            [[ $# -ge 2 ]] || { echo "[ERROR] --data-dir にはパスが必要です" >&2; exit 2; }
            DATA_DIR="$2"
            shift 2
            ;;
        --ap-ssid)
            [[ $# -ge 2 ]] || { echo "[ERROR] --ap-ssid には値が必要です" >&2; exit 2; }
            AP_SSID="$2"
            shift 2
            ;;
        --ap-psk)
            [[ $# -ge 2 ]] || { echo "[ERROR] --ap-psk には値が必要です" >&2; exit 2; }
            AP_PSK="$2"
            shift 2
            ;;
        --user)
            [[ $# -ge 2 ]] || { echo "[ERROR] --user にはユーザ名が必要です" >&2; exit 2; }
            TARGET_USER="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "[ERROR] 不明なオプション: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

# -----------------------------------------------------------------------------
# ユーティリティ関数
# -----------------------------------------------------------------------------
log_info() { echo "[INFO]  $*"; }
log_warn() { echo "[WARN]  $*" >&2; }
log_err()  { echo "[ERROR] $*" >&2; }

run_cmd() {
    if [[ "$DRY_RUN" -eq 1 ]]; then
        printf '[DRY-RUN]'
        printf ' %q' "$@"
        printf '\n'
        return 0
    fi
    "$@"
}

require_root() {
    if [[ "$DRY_RUN" -eq 1 || "$INIT_DATA_ONLY" -eq 1 ]]; then
        return 0
    fi
    if [[ "$(id -u)" -ne 0 ]]; then
        log_err "root 権限で実行してください (例: sudo $0)"
        exit 1
    fi
}

detect_boot_dir() {
    if [[ -d /boot/firmware ]]; then
        echo "/boot/firmware"
    else
        echo "/boot"
    fi
}

atomic_write_from_stdin() {
    local target="$1"
    local mode="${2:-0644}"
    if [[ "$DRY_RUN" -eq 1 ]]; then
        log_info "[DRY-RUN] ファイル生成: ${target} (mode ${mode})"
        cat >/dev/null
        return 0
    fi
    local dir tmp
    dir="$(dirname "$target")"
    mkdir -p "$dir"
    tmp="${target}.tmp.$$"
    cat >"$tmp"
    chmod "$mode" "$tmp"
    sync "$tmp" 2>/dev/null || true
    mv -f "$tmp" "$target"
}

# -----------------------------------------------------------------------------
# 1. 初期 JSON 生成（docs/PROTOCOL.md 準拠）
# -----------------------------------------------------------------------------
init_data_layout() {
    log_info "=== /data ディレクトリ構成と初期JSONの準備 (${DATA_DIR}) ==="
    if [[ "$INIT_DATA_ONLY" -eq 0 && "$DRY_RUN" -eq 0 ]] && ! mountpoint -q "$DATA_DIR" 2>/dev/null; then
        log_warn "${DATA_DIR} に独立パーティション (LABEL=MIGRY_DATA) が未マウントのため、ルートFS側への初期JSON生成をスキップします。"
        log_warn "MIGRY_DATA をマウント後に 'sudo $0 --init-data-only --data-dir ${DATA_DIR}' を実行してください。"
        return 0
    fi
    local subdirs=("presets" "nam" "ir" "recordings")
    for sub in "${subdirs[@]}"; do
        run_cmd mkdir -p "${DATA_DIR}/${sub}"
    done

    local sys_json="${DATA_DIR}/system.json"
    if [[ -f "$sys_json" ]]; then
        log_info "既存のためスキップ: ${sys_json}"
    else
        log_info "初期 system.json を生成: ${sys_json}"
        atomic_write_from_stdin "$sys_json" 0644 <<EOF
{
  "schema_version": 1,
  "boot_patch_id": 1,
  "tuner_ref_hz": 440.0,
  "led_max_brightness_pct": 40,
  "wifi_ap": {
    "connection_name": "${AP_CON_NAME}",
    "ssid": "${AP_SSID}",
    "ip_cidr": "${AP_IP_CIDR}",
    "hostname": "${HOSTNAME_TARGET}.local"
  }
}
EOF
    fi

    local preset_001="${DATA_DIR}/presets/001.json"
    if [[ -f "$preset_001" ]]; then
        log_info "既存のためスキップ: ${preset_001}"
    else
        log_info "初期プリセット 001.json を生成: ${preset_001}"
        atomic_write_from_stdin "$preset_001" 0644 <<'EOF'
{
  "schema_version": 1,
  "revision": 0,
  "patch_id": 1,
  "name": "Init Patch",
  "bypass": false,
  "ch1": {
    "pad": false,
    "mute": false,
    "input_gain_db": 0.0,
    "nam": {
      "enabled": false,
      "file": "",
      "input_trim_db": 0.0,
      "output_level_db": 0.0
    },
    "ir": {
      "enabled": false,
      "file": "",
      "level_db": 0.0,
      "low_cut_hz": 80.0,
      "high_cut_hz": 8500.0
    },
    "fx": [
      {
        "slot": 0,
        "type": "comp",
        "enabled": false,
        "params": {
          "threshold_db": -18.0,
          "ratio": 4.0,
          "attack_ms": 10.0,
          "release_ms": 80.0,
          "makeup_db": 0.0
        }
      },
      {
        "slot": 1,
        "type": "drive",
        "enabled": false,
        "params": {
          "drive": 0.35,
          "tone": 0.50,
          "level": 0.70,
          "mix": 1.0
        }
      },
      {
        "slot": 2,
        "type": "mod",
        "enabled": false,
        "params": {
          "mode": 0,
          "rate_hz": 0.8,
          "depth": 0.35,
          "mix": 0.30
        }
      },
      {
        "slot": 3,
        "type": "delay_reverb",
        "enabled": false,
        "params": {
          "delay_ms": 380.0,
          "feedback": 0.30,
          "delay_mix": 0.20,
          "reverb_decay": 0.45,
          "reverb_mix": 0.20
        }
      }
    ],
    "level_db": 0.0,
    "pan": 0.0
  },
  "ch2": {
    "pad": false,
    "mute": false,
    "input_gain_db": 0.0,
    "eq": {
      "low_db": 0.0,
      "mid_db": 0.0,
      "mid_freq_hz": 800.0,
      "high_db": 0.0
    },
    "send_fx_db": -60.0,
    "level_db": 0.0,
    "pan": 0.0
  },
  "ch3": {
    "pad": false,
    "mute": true,
    "input_gain_db": 0.0,
    "eq": {
      "low_db": 0.0,
      "mid_db": 0.0,
      "mid_freq_hz": 800.0,
      "high_db": 0.0
    },
    "send_fx_db": -60.0,
    "level_db": 0.0,
    "pan": 0.0
  },
  "master": {
    "output_level_db": -6.0,
    "limiter_enabled": true,
    "limiter_ceiling_db": -1.0,
    "hp_level_db": -6.0
  },
  "footswitches": [
    { "index": 0, "label": "FX1 COMP", "target": "ch1.fx[0].enabled", "mode": "toggle", "color": "#2ECC71" },
    { "index": 1, "label": "FX2 DRV",  "target": "ch1.fx[1].enabled", "mode": "toggle", "color": "#E67E22" },
    { "index": 2, "label": "FX3 MOD",  "target": "ch1.fx[2].enabled", "mode": "toggle", "color": "#3498DB" },
    { "index": 3, "label": "FX4 AMB",  "target": "ch1.fx[3].enabled", "mode": "toggle", "color": "#9B59B6" },
    { "index": 4, "label": "PATCH -",  "target": "system.patch_prev", "mode": "momentary", "color": "#95A5A6" },
    { "index": 5, "label": "PATCH +",  "target": "system.patch_next", "mode": "momentary", "color": "#95A5A6" },
    { "index": 6, "label": "TUNER",    "target": "system.tuner",      "mode": "toggle", "color": "#F1C40F" },
    { "index": 7, "label": "BYPASS",   "target": "bypass",            "mode": "toggle", "color": "#E74C3C" }
  ]
}
EOF
    fi
}

# -----------------------------------------------------------------------------
# 2. 必要パッケージ導入
# -----------------------------------------------------------------------------
install_packages() {
    log_info "=== 必要パッケージの確認・導入 ==="
    local pkgs=(rfkill gpiod avahi-daemon alsa-utils dnsmasq-base)
    local missing=()
    for p in "${pkgs[@]}"; do
        if ! dpkg -s "$p" >/dev/null 2>&1; then
            missing+=("$p")
        fi
    done

    if [[ "${#missing[@]}" -gt 0 ]]; then
        run_cmd apt-get update -qq
        run_cmd env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "${missing[@]}"
    else
        log_info "基本パッケージは導入済みです (${pkgs[*]})"
    fi

    # python3-libgpiod は任意（未提供環境では gpioget CLI にフォールバック）
    if ! dpkg -s python3-libgpiod >/dev/null 2>&1; then
        if [[ "$DRY_RUN" -eq 1 ]]; then
            log_info "[DRY-RUN] apt-get install -y python3-libgpiod (利用可能な場合)"
        else
            env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends python3-libgpiod >/dev/null 2>&1 || \
                log_warn "python3-libgpiod の導入をスキップしました (gpioget CLI フォールバックを使用します)"
        fi
    fi
}

# -----------------------------------------------------------------------------
# 3. PulseAudio / PipeWire 無効化（ALSA 直結）＋ シリアルコンソール停止
# -----------------------------------------------------------------------------
disable_audio_daemons_and_serial_getty() {
    log_info "=== PulseAudio / PipeWire 無効化（ALSA直結） ==="
    local user_units=(
        pulseaudio.service
        pulseaudio.socket
        pipewire.service
        pipewire.socket
        pipewire-pulse.service
        pipewire-pulse.socket
        wireplumber.service
    )
    for unit in "${user_units[@]}"; do
        if systemctl --global list-unit-files "$unit" >/dev/null 2>&1; then
            run_cmd systemctl --global disable "$unit" || true
            run_cmd systemctl --global mask "$unit" || true
        fi
    done

    local sys_units=(
        pulseaudio.service
        pipewire.service
        serial-getty@ttyAMA0.service
        serial-getty@serial0.service
    )
    for unit in "${sys_units[@]}"; do
        if systemctl list-unit-files "$unit" >/dev/null 2>&1; then
            run_cmd systemctl stop "$unit" || true
            run_cmd systemctl disable "$unit" || true
            run_cmd systemctl mask "$unit" || true
        fi
    done
}

# -----------------------------------------------------------------------------
# 4. /boot/firmware/cmdline.txt と config.txt の更新
# -----------------------------------------------------------------------------
configure_boot_files() {
    local boot_dir
    boot_dir="$(detect_boot_dir)"
    local cmdline="${boot_dir}/cmdline.txt"
    local config="${boot_dir}/config.txt"

    log_info "=== ブート設定の更新 (${boot_dir}) ==="

    # --- cmdline.txt ---
    if [[ -f "$cmdline" ]]; then
        local orig new_line
        orig="$(tr -d '\r\n' < "$cmdline")"
        # console=serial0,... / ttyAMA0,... / ttyS0,... を除去（COBS UART パケット破損防止）
        new_line="$(printf '%s' "$orig" | sed -E 's/(^|[[:space:]])console=(serial0|ttyAMA0|ttyS0),[^[:space:]]+//g' | tr -s ' ' | sed -E 's/^ //; s/ $//')"

        local required_params=("isolcpus=2,3" "nohz_full=2,3" "rcu_nocbs=2,3")
        for param in "${required_params[@]}"; do
            if ! grep -Eq "(^|[[:space:]])${param}($|[[:space:]])" <<< "$new_line"; then
                new_line="${new_line} ${param}"
            fi
        done

        if [[ "$new_line" != "$orig" ]]; then
            if [[ "$DRY_RUN" -eq 1 ]]; then
                log_info "[DRY-RUN] ${cmdline} 更新内容:"
                log_info "  BEFORE: ${orig}"
                log_info "  AFTER : ${new_line}"
            else
                [[ -f "${cmdline}.migry.bak" ]] || cp -a "$cmdline" "${cmdline}.migry.bak"
                printf '%s\n' "$new_line" > "${cmdline}.tmp"
                mv -f "${cmdline}.tmp" "$cmdline"
                log_info "${cmdline} を更新しました"
            fi
        else
            log_info "${cmdline} は既に設定済みです"
        fi
    else
        log_warn "${cmdline} が見つかりません（Pi 実機以外での実行を想定してスキップ）"
    fi

    # --- config.txt ---
    if [[ -f "$config" ]]; then
        local entries=("enable_uart=1" "dtoverlay=miniuart-bt")
        local to_add=()
        for entry in "${entries[@]}"; do
            if ! grep -Eq "^[[:space:]]*${entry}([[:space:]]*(#.*)?)?$" "$config"; then
                to_add+=("$entry")
            fi
        done

        if [[ "${#to_add[@]}" -gt 0 ]]; then
            if [[ "$DRY_RUN" -eq 1 ]]; then
                log_info "[DRY-RUN] ${config} へ追記: ${to_add[*]}"
            else
                [[ -f "${config}.migry.bak" ]] || cp -a "$config" "${config}.migry.bak"
                {
                    printf '\n# --- migry v6.0 PL011 UART0 (460800bps COBS) ---\n'
                    for entry in "${to_add[@]}"; do
                        printf '%s\n' "$entry"
                    done
                } >> "$config"
                log_info "${config} へ追記しました: ${to_add[*]}"
            fi
        else
            log_info "${config} は既に設定済みです"
        fi
    else
        log_warn "${config} が見つかりません（Pi 実機以外での実行を想定してスキップ）"
    fi
}

# -----------------------------------------------------------------------------
# 5. リアルタイム音声権限（limits.d & グループ）
# -----------------------------------------------------------------------------
configure_rt_limits() {
    log_info "=== リアルタイム音声権限 (/etc/security/limits.d/99-migry-audio.conf) ==="
    atomic_write_from_stdin "/etc/security/limits.d/99-migry-audio.conf" 0644 <<'EOF'
# migry v6.0 real-time audio scheduling limits
@audio   -  rtprio     95
@audio   -  memlock    unlimited
EOF

    if id "$TARGET_USER" >/dev/null 2>&1; then
        for grp in audio dialout gpio; do
            if getent group "$grp" >/dev/null 2>&1; then
                run_cmd usermod -aG "$grp" "$TARGET_USER"
            fi
        done
    else
        log_warn "ユーザ '${TARGET_USER}' が存在しないためグループ追加をスキップしました"
    fi
}

# -----------------------------------------------------------------------------
# 6. /data RW パーティション登録 (/etc/fstab)
# -----------------------------------------------------------------------------
configure_data_fstab() {
    log_info "=== /data RW マウント設定 (/etc/fstab) ==="
    local fstab_line="LABEL=MIGRY_DATA ${DATA_DIR} ext4 defaults,noatime,nofail 0 2"
    run_cmd mkdir -p "$DATA_DIR"

    if [[ -f /etc/fstab ]]; then
        if grep -Eq "^[[:space:]]*LABEL=MIGRY_DATA[[:space:]]" /etc/fstab || \
           grep -Eq "[[:space:]]${DATA_DIR}[[:space:]]" /etc/fstab; then
            log_info "/etc/fstab に ${DATA_DIR} エントリは既に存在します"
        else
            if [[ "$DRY_RUN" -eq 1 ]]; then
                log_info "[DRY-RUN] /etc/fstab へ追記: ${fstab_line}"
            else
                printf '%s\n' "$fstab_line" >> /etc/fstab
                log_info "/etc/fstab へ追記しました: ${fstab_line}"
            fi
        fi
    fi

    # パーティションが存在し未マウントならマウントを試行
    if [[ "$DRY_RUN" -eq 0 ]]; then
        if ! mountpoint -q "$DATA_DIR" 2>/dev/null; then
            if blkid -L MIGRY_DATA >/dev/null 2>&1; then
                mount "$DATA_DIR" && log_info "${DATA_DIR} をマウントしました"
            else
                log_warn "LABEL=MIGRY_DATA パーティションが未検出です。作成後に 'sudo mount -a' でマウントしてください。"
            fi
        fi
    fi
}

# -----------------------------------------------------------------------------
# 7. Wi-Fi AP (migry-ap: 192.168.4.1/24) & Avahi (migry.local)
# -----------------------------------------------------------------------------
configure_wifi_ap_and_mdns() {
    log_info "=== Wi-Fi AP (${AP_CON_NAME} / ${AP_IP_CIDR}) および mDNS (${HOSTNAME_TARGET}.local) 設定 ==="

    # ホスト名 & Avahi
    if command -v hostnamectl >/dev/null 2>&1; then
        local cur_host
        cur_host="$(hostname 2>/dev/null || true)"
        if [[ "$cur_host" != "$HOSTNAME_TARGET" ]]; then
            run_cmd hostnamectl set-hostname "$HOSTNAME_TARGET"
        fi
    fi

    if [[ -f /etc/hosts ]] && ! grep -Eq "[[:space:]]${HOSTNAME_TARGET}($|[[:space:]])" /etc/hosts; then
        if [[ "$DRY_RUN" -eq 1 ]]; then
            log_info "[DRY-RUN] /etc/hosts へ '127.0.1.1 ${HOSTNAME_TARGET}' を追記"
        else
            printf '127.0.1.1\t%s\n' "$HOSTNAME_TARGET" >> /etc/hosts
        fi
    fi

    if systemctl list-unit-files avahi-daemon.service >/dev/null 2>&1; then
        run_cmd systemctl enable avahi-daemon.service
        run_cmd systemctl start avahi-daemon.service || true
    fi

    # NetworkManager (nmcli) 優先、不在時は hostapd + dnsmasq 構成ファイルを生成
    if command -v nmcli >/dev/null 2>&1; then
        if nmcli -t -f NAME con show 2>/dev/null | grep -Fxq "$AP_CON_NAME"; then
            log_info "NetworkManager プロファイル '${AP_CON_NAME}' を更新します"
        else
            log_info "NetworkManager プロファイル '${AP_CON_NAME}' を新規作成します"
            run_cmd nmcli con add type wifi ifname wlan0 mode ap con-name "$AP_CON_NAME" ssid "$AP_SSID"
        fi

        run_cmd nmcli con modify "$AP_CON_NAME" \
            802-11-wireless.mode ap \
            802-11-wireless.band bg \
            802-11-wireless.channel 6 \
            802-11-wireless.ssid "$AP_SSID" \
            ipv4.method shared \
            ipv4.addresses "$AP_IP_CIDR" \
            ipv6.method disabled \
            wifi-sec.key-mgmt wpa-psk \
            wifi-sec.psk "$AP_PSK" \
            connection.autoconnect no
        log_info "Wi-Fi AP プロファイル '${AP_CON_NAME}' 設定完了 (自動接続OFF: 3段SW制御)"
    else
        log_warn "nmcli が見つからないため hostapd + dnsmasq フォールバック設定を生成します"
        if ! command -v hostapd >/dev/null 2>&1 || ! command -v dnsmasq >/dev/null 2>&1; then
            log_warn "hostapd / dnsmasq が未導入です。NetworkManager を使わない場合は 'sudo apt-get install -y hostapd dnsmasq' を実行してください。"
        fi
        atomic_write_from_stdin "/etc/hostapd/hostapd-migry.conf" 0600 <<EOF
interface=wlan0
driver=nl80211
ssid=${AP_SSID}
hw_mode=g
channel=6
wmm_enabled=0
auth_algs=1
wpa=2
wpa_passphrase=${AP_PSK}
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
EOF
        atomic_write_from_stdin "/etc/default/hostapd" 0644 <<'EOF'
# migry v6.0 hostapd fallback configuration
DAEMON_CONF="/etc/hostapd/hostapd-migry.conf"
EOF
        atomic_write_from_stdin "/etc/dnsmasq.d/migry-ap.conf" 0644 <<EOF
interface=wlan0
dhcp-range=192.168.4.10,192.168.4.50,255.255.255.0,12h
address=/${HOSTNAME_TARGET}.local/192.168.4.1
EOF
    fi
}

# -----------------------------------------------------------------------------
# 8. スクリプトと systemd ユニットの配置・有効化
# -----------------------------------------------------------------------------
install_services() {
    log_info "=== migry-wireless-sw.py および systemd ユニット配置 ==="
    local sw_src="${SCRIPT_DIR}/migry-wireless-sw.py"
    local unit_dir="${SCRIPT_DIR}/systemd"

    [[ -f "$sw_src" ]] || { log_err "見つかりません: ${sw_src}"; exit 1; }
    run_cmd install -m 0755 "$sw_src" /usr/local/bin/migry-wireless-sw.py

    local units=(
        "migry-wireless-sw.service"
        "migry-dsp.service"
        "migry-ctrl.service"
    )
    for u in "${units[@]}"; do
        local src="${unit_dir}/${u}"
        [[ -f "$src" ]] || { log_err "見つかりません: ${src}"; exit 1; }
        run_cmd install -m 0644 "$src" "/etc/systemd/system/${u}"
    done

    run_cmd systemctl daemon-reload
    for u in "${units[@]}"; do
        run_cmd systemctl enable "$u"
    done
}

# -----------------------------------------------------------------------------
# 9. 電源ブチ切り耐性 (overlayfs) — 明示指定時のみ有効化
# -----------------------------------------------------------------------------
configure_overlayfs() {
    if [[ "$ENABLE_OVERLAY" -ne 1 ]]; then
        log_info "=== overlayfs: 無効のまま維持（事前検証・デバッグモード） ==="
        log_info "本番ロックするには動作確認後に以下を実行してください:"
        log_info "  sudo $0 --enable-overlay"
        return 0
    fi

    log_info "=== overlayfs 有効化 (本番ロック: OS Read-Only 化) ==="
    if [[ "$DRY_RUN" -eq 0 ]] && ! mountpoint -q "$DATA_DIR" 2>/dev/null; then
        log_warn "${DATA_DIR} が独立パーティションとしてマウントされていません。プリセット保存先を確認してください。"
    fi

    if command -v raspi-config >/dev/null 2>&1; then
        run_cmd raspi-config nonint enable_overlayfs
        log_info "overlayfs を有効化しました。次回の再起動から OS 領域が Read-Only 保護されます。"
    else
        log_err "raspi-config が見つかりません。Raspberry Pi OS 上で実行してください。"
        exit 1
    fi
}

# -----------------------------------------------------------------------------
# メイン処理
# -----------------------------------------------------------------------------
main() {
    require_root

    if [[ "$INIT_DATA_ONLY" -eq 1 ]]; then
        init_data_layout
        log_info "完了 (--init-data-only)"
        return 0
    fi

    log_info "migry v6.0 OS 基盤セットアップを開始します (DRY_RUN=${DRY_RUN}, ENABLE_OVERLAY=${ENABLE_OVERLAY})"
    install_packages
    disable_audio_daemons_and_serial_getty
    configure_boot_files
    configure_rt_limits
    configure_data_fstab
    init_data_layout
    configure_wifi_ap_and_mdns
    install_services
    configure_overlayfs

    log_info "============================================================"
    log_info "migry v6.0 OS 基盤セットアップが完了しました。"
    log_info "ブート設定 (isolcpus / PL011 UART0 / overlayfs) を反映するため、"
    log_info "確認後に 'sudo reboot' で再起動してください。"
    log_info "============================================================"
}

main "$@"
