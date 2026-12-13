# migry v6.0 Step 1: Pi側 ALSA直結 3in/2out 耐久テストスイート

ブレッドボード段階での **30分 XRUN=0 耐久検証** 用テストスイートです。Raspberry Pi 上で ALSA (`libasound`) へ直接アクセスし、RP2040-Zero (UAC1 3in/2out, 48kHz / S24_3LE) とのフルデュプレックス通信を擬似本番負荷付きで検証します。

## ファイル構成

- `uac1_soak.c` : ALSA直結 3in/2out 耐久テスト本体（C99 + `libasound`、`SCHED_FIFO`/prio 80、`mlockall`、CPUピン留め、3→2ミキシング＋ダミーDSP負荷）
- `run_soak_test.sh` : 事前チェック・ビルド・擬似本番負荷（5秒おき Atomic プリセット保存 + ローカルHTTP負荷）・30分実行・最終サマリ表示ラッパー

---

## 1. Raspberry Pi 側の事前設定

### 1-1. 必要パッケージの導入
```bash
sudo apt-get update
sudo apt-get install -y build-essential libasound2-dev alsa-utils curl python3
```

### 1-2. CPUコア分離（`/boot/firmware/cmdline.txt`）
オーディオ処理用コア（CPU 2, 3）を OS スケジューラから分離します。`/boot/firmware/cmdline.txt` の **既存1行の末尾** にスペース区切りで追記してください（改行しないこと）。

```text
isolcpus=2,3
```

### 1-3. リアルタイム権限設定（`/etc/security/limits.d/audio.conf`）
```bash
sudo tee /etc/security/limits.d/audio.conf >/dev/null <<'EOF'
@audio   -  rtprio     95
@audio   -  memlock    unlimited
EOF
sudo usermod -aG audio "$USER"
```

設定後、**Raspberry Pi を再起動**します。再起動後、以下で反映を確認できます。
```bash
cat /sys/devices/system/cpu/isolated   # 2-3 と表示されればOK
ulimit -r                              # 95 と表示されればOK
```

---

## 2. RP2040-Zero との USB 接続・認識確認

RP2040-Zero（Step 1 UAC1 3in/2out ファームウェア書き込み済み）を Raspberry Pi の USB ポートへ接続し、ALSA カード名を確認します。

```bash
cat /proc/asound/cards
arecord -l
aplay -l
```

`migry`（例: `card 1: migry [migry]`）が表示されていれば、`--device hw:CARD=migry,DEV=0` で直結可能です。カード名が異なる場合は実行時に `--device hw:CARD=<カード名>,DEV=0` を指定してください。

---

## 3. 30分耐久テストの実行

```bash
chmod +x run_soak_test.sh

# 本番条件（30分 / 64フレーム / 2ピリオド / CPU 2固定 / 擬似本番負荷あり）
./run_soak_test.sh --device hw:CARD=migry,DEV=0 --period 64 --periods 2 --duration 1800 --cpu 2
```

### よく使うオプション例
- 疎通確認（60秒スモークテスト）：
  `./run_soak_test.sh --duration 60`
- 128フレーム条件での比較検証：
  `./run_soak_test.sh --period 128 --periods 2 --duration 1800`
- DSP演算負荷を強めてマージン確認：
  `./run_soak_test.sh --dsp-load 32 --duration 1800`
- ローカルHTTP負荷をオフにして切り分け：
  `./run_soak_test.sh --no-net-load --duration 1800`

---

## 4. 出力と合否判定の見方

実行中は **10秒ごと** に進捗が出力されます。
```text
[STAT] t=  10.0s/1800s | cap_xrun=0 play_xrun=0 | win_avg=48.2 us win_max=112.4 us | loops=7500
```

テスト終了時に最終サマリと終了コードが返ります。

| 判定 | 終了コード | 条件 |
| :--- | :--- | :--- |
| **PASS** | `0` | 30分間 `CAP_XRUN=0` かつ `PLAY_XRUN=0` |
| **FAIL** | `1` | Capture または Playback で 1回以上の XRUN 発生（または途中中断） |
| **ERROR** | `2` | デバイス未検出・フォーマット不一致・ビルド失敗などの設定エラー |

### 目安と切り分けポイント
- **1ピリオドの時間予算**：`--period 64` @ 48kHz は **1333.3 µs**、`--period 128` は **2666.7 µs** です。`MAX_LOOP_US` が予算に対して十分余裕があることを確認してください。
- **XRUN が発生した場合**：
  1. `isolcpus=2,3` と `ulimit -r`（`SCHED_FIFO` 優先度80）が有効になっているかログ冒頭を確認
  2. `--no-net-load` や `--period 48` / `96`（USB 1.1 FS の 1ms = 48 フレームの整数倍）、`--periods 3`、`--period 128` で再現性を比較し、USB 帯域・フレーム整合・ホスト割り込み・DSP 負荷のいずれが支配的か切り分ける
  3. テストログは `/tmp/migry_soak_YYYYMMDD_HHMMSS.log` に自動保存されます
