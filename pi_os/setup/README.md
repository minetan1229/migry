# migry v6.0 Raspberry Pi 4B OS 基盤セットアップ手順（Step 3）

64-bit Raspberry Pi OS Lite（Bookworm 以降）上に、電源ブチ切り耐性（`overlayfs` + `/data` RW 分離）、リアルタイム音声基盤（ALSA 直結・CPU 2/3 隔離・PL011 UART0 460800 bps 安定化）、無線 3 段スライドスイッチ連動 `rfkill` / Wi-Fi AP、および 2 プロセス自動起動（`migry-dsp` / `migry-ctrl`）を構築します。

## ファイル一覧

| ファイル | 役割 |
| :--- | :--- |
| `setup_migry_os.sh` | OS 基盤構築スクリプト（冪等、`--dry-run` / `--enable-overlay` 対応） |
| `migry-wireless-sw.py` | 3 段スライド SW（GPIO17/27）読み取り & `rfkill` / `nmcli` AP 制御デーモン |
| `systemd/migry-wireless-sw.service` | 無線 3 段 SW デーモン常駐ユニット |
| `systemd/migry-dsp.service` | リアルタイム DSP エンジン用ユニット（CPU 2/3, `SCHED_FIFO` 優先度 80） |
| `systemd/migry-ctrl.service` | 制御・Web UI・UART プロセス用ユニット（CPU 0/1） |

---

## 1. OS 焼き込み（64-bit Raspberry Pi OS Lite）

1. **Raspberry Pi Imager** で以下を選択して microSD（32 GB 以上推奨）へ書き込みます。
   - **Device**: Raspberry Pi 4
   - **OS**: Raspberry Pi OS Lite (64-bit)（Bookworm 以降・Desktop なし）
2. OS カスタマイズ設定で **SSH 有効化**、ホスト名 `migry`、初期ユーザ（例：`pi`）を設定します。
3. 初回起動後、SSH ログインして OS を最新化します。

```bash
sudo apt-get update && sudo apt-get full-upgrade -y
```

---

## 2. SD 第 3 パーティション（`MIGRY_DATA`）の作成

`overlayfs` 有効化後もプリセット・`.nam`・IR `.wav`・録音を安全に永続化するため、OS（`p2`）とは分離した第 3 パーティション（`p3`、ラベル `MIGRY_DATA`）を作成します。

> **推奨**：作業用 Linux PC（または USB カードリーダ）上でルートパーティション（`p2`）を 8〜12 GB に縮小し、空き領域に `p3` を作成するのが最も安全です。

```bash
# 例: 作業用 PC 上で /dev/sdX の第 3 パーティションを作成した場合（デバイス名は lsblk で要確認）
# 1) parted / gparted で p2 を 8GB〜12GB へ縮小し、残りを ext4 用 p3 として確保
# 2) p3 をラベル MIGRY_DATA でフォーマット
sudo mkfs.ext4 -L MIGRY_DATA /dev/sdX3

# ラベル確認
lsblk -f /dev/sdX
```

Pi で起動後、`blkid -L MIGRY_DATA` が `/dev/mmcblk0p3` を返せば準備完了です。

---

## 3. `setup_migry_os.sh` の実行

まず `--dry-run` で変更内容を確認し、問題なければ通常実行します（この時点では `overlayfs` は**無効**のままなので、デバッグや Step 4/5 のバイナリ配置をそのまま行えます）。

```bash
cd pi_os/setup
chmod +x setup_migry_os.sh migry-wireless-sw.py

# 1) 変更内容の事前確認
./setup_migry_os.sh --dry-run

# 2) セットアップ実行（WPA2 パスフレーズは必要に応じて --ap-psk で変更）
sudo ./setup_migry_os.sh --ap-ssid migry-ap --ap-psk migryv600

# 3) カーネル引数 (isolcpus / PL011 UART0) を反映するため再起動
sudo reboot
```

---

## 4. 動作テスト・確認

再起動後、以下の項目を順番に確認します。

```bash
# 1) CPU 隔離とシリアルコンソール除去の確認 (console=serial0 / ttyAMA0 が無いこと)
cat /proc/cmdline
cat /sys/devices/system/cpu/isolated   # -> 2-3

# 2) PL011 UART0 が /dev/ttyAMA0 として生えていること
ls -l /dev/serial0 /dev/ttyAMA0

# 3) /data パーティションのマウントと初期 JSON 確認
df -h /data
ls -la /data /data/presets

# 4) 無線 3 段 SW のドライラン検証 → 実機スイッチ切替ログ確認
python3 /usr/local/bin/migry-wireless-sw.py --simulate off --dry-run
python3 /usr/local/bin/migry-wireless-sw.py --simulate wifi --dry-run
sudo systemctl status migry-wireless-sw.service
journalctl -u migry-wireless-sw.service -n 20 --no-pager

# 5) 3 段 SW を Wi-Fi 側にした状態で rfkill と AP 状態を確認
rfkill list
nmcli con show --active   # -> migry-ap が有効、スマホ等から http://migry.local または 192.168.4.1 に到達可能

# 6) 2 プロセスユニットの有効化確認（Step 5 バイナリ未配置時は ConditionPathExists で正常スキップ）
systemctl is-enabled migry-dsp.service migry-ctrl.service
```

> **配線注記（GPIO17 / GPIO27 の割当）**：  
> `migry-wireless-sw.py` の既定値（`GPIO17=BLE` / `GPIO27=Wi-Fi`）は `docs/REQUIREMENTS.md` および `docs/WIRING_NETLIST.md` と完全一致しています。もし物理配線を逆に組んだ場合のみ、`systemd/migry-wireless-sw.service` の `ExecStart` に `--gpio-ble 27 --gpio-wifi 17` を指定して再配置してください。

---

## 5. 本番ロック（`--enable-overlay` による電源ブチ切り耐性）

Step 5 の `migry-dsp` / `migry-ctrl` バイナリ配置および実機動作確認がすべて完了したら、OS 領域を Read-Only（`overlayfs`）化します。

```bash
sudo ./setup_migry_os.sh --enable-overlay
sudo reboot
```

再起動後、`mount | grep ' / '` が `overlay` であり、かつ `mount | grep ' /data '` が `ext4 (rw,noatime)` になっていれば本番ロック完了です。以降はシャットダウン操作なしで電源を切っても OS 領域は破損しません。

---

## 6. メンテナンス時の一時解除手順

OS アップデートや `/usr/local/bin/migry-dsp`・`migry-ctrl` の差し替えを行う場合は、一時的に `overlayfs` を解除します。

```bash
# 1) overlayfs 解除 → 再起動
sudo raspi-config nonint disable_overlayfs
sudo reboot

# 2) メンテナンス作業（バイナリ更新・設定変更など）を実施

# 3) 再度 overlayfs を有効化して本番ロック → 再起動
sudo raspi-config nonint enable_overlayfs
sudo reboot
```
