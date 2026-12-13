# migry v6.0 ハードウェア立ち上げ＆統合テスト手順書（Step 6）

**版数**: v6.0-rev1（`docs/ROADMAP.md` / `docs/WIRING_NETLIST.md` / `docs/PROTOCOL.md` 準拠）  
**対象**: Board 1（アナログ・電源・ADC/DAC・リレー）、Board 2（RP2040-Zero・MCP23017・IPS・37球 LED）、Raspberry Pi 4B（`migry-dsp` / `migry-ctrl` / `web_ui`）

本書は、migry v6.0 の初回通電から Phase 1（MVP）出荷判定までを **IC を 1 個も焼損させずに** 完了させるための段階的検証プロトコルである。必ず **Stage 0 から順番に** 実施し、各 Stage の合格基準を満たすまで次へ進まないこと。

## 必要計測器・治具一覧

| 機器・治具 | 用途 | 推奨スペック |
| :--- | :--- | :--- |
| デジタルマルチメータ（テスター） | コールドチェック導通・抵抗・ダイオード・DC 電圧測定 | 導通ブザー・mV レンジ付き |
| 安定化電源（電流制限付き） | Stage 1 初回通電（DC 9.0 V / 制限 300 mA） | 0〜12 V / 電流リミット設定可能（未所持時は 9V 電池＋保護抵抗または USB-C PD 9V アダプタで慎重に確認） |
| オシロスコープ または ロジックアナライザ | Stage 2 クロック確認（12.288 MHz / 3.072 MHz / 48 kHz） | 帯域 50 MHz 以上（または 24 MHz 以上ロジアナ） |
| オーディオ信号源 & モニタ | 1 kHz 正弦波テスト、ギター／ベース／マイク／ライン実音確認 | スマホ発信器アプリまたはギター、ヘッドホン・アンプ |
| USB-C PD 9V 電源 & DC 9V アダプタ | 入力 OR 保護切替確認・モバイルバッテリー連続稼働確認 | PD 9V/2A 以上、DC 9V センターマイナス（エフェクター用） |

## Stage 0: 通電前コールドチェック（無通電）

**前提**: すべての電源（USB-C PD / DC 9V / USB ケーブル）を外し、Board 1 と Board 2 の基板間ハーネス（`J_PWR`, `J_SIG`）も未接続の状態で行う。

### 0.1 電源レール対 GND 短絡・抵抗チェック

テスターを抵抗レンジ（および導通レンジ）にし、各電源レールと基準 GND 間の抵抗を測定する。電解コンデンサ充電のため測定値が徐々に上昇するのが正常であり、**安定後に数 Ω 以下（導通ブザー鳴動継続）なら即座にハンダブリッジ・部品逆実装を修正する**。

| 測定対象レール | 基準 GND（黒プローブ） | 測定ポイント例 | 合格基準（無通電・安定後） |
| :--- | :--- | :--- | :--- |
| `V_BUS_9V` | `PGND` | `F1` 後段 / `D3 (SMBJ12A)` カソード | `> 1 kΩ`（短絡なし） |
| `5V_D` | `PGND` | `J_PWR` Pin 1, 2 / `1000 µF`（＋）側 | `> 500 Ω`（短絡なし） |
| `9V_A` | `AGND` | `FB1` 後段 / `U6`, `U7` Pin 8 | `> 1 kΩ`（短絡なし） |
| `5V_A` | `AGND` | `TA4805S` Pin 2 / `U4`, `U5` Pin 8 | `> 1 kΩ`（短絡なし） |
| `3V3_A` | `AGND` / `DGND` | `NJM2845DL1-33` Pin 3 / `U1`, `U2` Pin 4 | `> 500 Ω`（短絡なし） |
| `3V3_D`（Board 2） | `DGND` | RP2040-Zero `3V3` / `MCP23017` Pin 9 | `> 500 Ω`（短絡なし） |
| `VREF_2V5` | `AGND` | `U6` Pin 1 | `> 1 kΩ`（短絡なし） |
| `VREF_4V5` | `AGND` | `U6` Pin 7 | `> 1 kΩ`（短絡なし） |

### 0.2 ケルビン分岐スター GND 導通確認

1. Board 1 の `PGND` 親ハブ（`1000 µF` マイナス端子直近）と、ADC 直下の `DGND⇔AGND` 1 点スター点間の抵抗が **`< 0.5 Ω`** であること。
2. 入力ジャック（IN1〜3）のスリーブ（`AGND`）が樹脂／絶縁ジャックで筐体金属と絶縁され、Board 1 の `AGND` ゾーン経由で 1 点スター点のみに接続されていること。

### 0.3 極性・保護部品・致命的ピン配列の目視＆導通確認

以下は 1 つでも誤ると IC を即座に破壊するため、**全項目を実物と照合**する。

- [ ] **入力 OR 保護**: DC 9V センターマイナスジャックの極性変換（外側 `+`）→ `D2 (SB540)` アノード、USB-C PD `CH224K` 出力 → `D1 (SB540)` アノード。両カソードが `F1`（3A ポリスイッチ）へ合流し、`F1` 導通が `< 0.5 Ω`、`D3 (SMBJ12A)` の極性（一方向品の場合カソード=`V_BUS_9V`）が正しいこと。電源丸スイッチ `SW_PWR` が `F1` 後段の `V_BUS_9V` に直列挿入されていること。
- [ ] **`TA4805S`（TO-220F）ピン配列【最重要】**: **7805 と 2 番・3 番が逆**である。正面（印字面）から左→右で **Pin 1 = IN (`V_BUS_9V`)、Pin 2 = OUT (`5V_A`)、Pin 3 = GND (`AGND`)** であることをテスター導通で確認する。さらに出力端に **`33 µF` 以上のアルミ電解コンデンサ**（セラミック単独不可）が極性正しく実装されていること。
- [ ] **`NJM2845DL1-33`（TO-252-3）ピン配列**: **Pin 1 = VIN (`5V_A`)、Pin 2（中央タブ）= GND (`AGND`/`DGND`)、Pin 3 = VOUT (`3V3_A`)** であることを導通確認する。
- [ ] **`MCP6022-I/P` (`U4`, `U5`) 5.5V 厳守**: `U4` Pin 8 および `U5` Pin 8 が **`5V_A` と導通（`< 1 Ω`）** し、**`9V_A` / `V_BUS_9V` とは絶縁（`> 10 kΩ`）** されていること。
- [ ] **電解コンデンサ極性**: `5V_D` 出力 `1000 µF/16V`、`9V_A` `100 µF/16V`、`5V_A` 出力 `33 µF` 以上、`3V3_A` `100 µF`、`U7 (NJM4556AD)` 電源 `100 µF` および出力 `220〜470 µF` の極性がすべて正しいこと。
- [ ] **ポップノイズ防止回路**:
  - `U3 (PCM5102A)` Pin 17 (`XSMT`) に **`1 µF` コンデンサが未実装**であり、`2.2 kΩ` 直列抵抗＋対 `DGND` `10 kΩ` プルダウンが実装されていること。
  - `U3` Pin 12 (`SCK`) が `DGND` に直結されていること。
  - `Q1 (2SC1815)` ベースに `1.5 kΩ` 直列＋対 `PGND` `10 kΩ` プルダウンが実装され、リレー `K1 (941H-2C-5D)` コイル＋が `5V_D`（`5V_A` ではない）、フライバックダイオード `1N4148` のカソードが `5V_D` 側であること。

## Stage 1: Board 1 単独電源立ち上げ

**前提**: Board 2・Raspberry Pi・オフボードハーネスはすべて未接続。DIP ソケット品（`U4`/`U5` `MCP6022-I/P`, `U6` `NJM2732D`, `U7` `NJM4556AD`）は **すべて抜いた状態**（ソケット空）で開始する。

### 1.1 初回通電と電源レール電圧測定

1. DC 9V 入力に安定化電源（**9.00 V / 電流制限 300 mA**）または DC 9V アダプタを接続し、`SW_PWR` を ON にする（電流制限電源がある場合、無負荷電流が **100 mA 未満** であることを確認）。
2. 下表のすべての電源レール電圧を測定し、合格範囲内であることを確認する。特に **`5V_A` が 5.20 V を超えた場合は即座に電源を切る**（`MCP6022` 保護）。
3. 電源を切り、`U6 (NJM2732D)` のみソケットへ挿入して再通電し、`VREF_2V5` と `VREF_4V5` を測定する。

| 電源ネット | 基準 GND | 公称値 | 合格範囲（Min 〜 Max） | 備考 |
| :--- | :--- | :---: | :---: | :--- |
| `V_BUS_9V` | `PGND` | 約 8.55 V | **8.20 V 〜 8.85 V** | 9.0 V − `SB540` Vf (≈ 0.45 V) |
| `5V_D` | `PGND` | 5.00 V | **4.90 V 〜 5.15 V** | 3A 同期整流 DC-DC 出力 |
| `9V_A` | `AGND` | 約 8.55 V | **8.20 V 〜 8.85 V** | `FB1` 経由、`V_BUS_9V` との差 `< 0.10 V` |
| `5V_A` | `AGND` | 5.00 V | **4.90 V 〜 5.10 V** | `TA4805S` 出力（**絶対上限 5.50 V**） |
| `3V3_A` | `AGND` | 3.30 V | **3.23 V 〜 3.37 V** | `NJM2845DL1-33` 出力 |
| `VREF_2V5` | `AGND` | 2.50 V | **2.45 V 〜 2.55 V** | `U6A` 出力（`5V_A` の 1/2 ± 2%） |
| `VREF_4V5` | `AGND` | 約 4.25 V | **4.05 V 〜 4.45 V** | `U6B` 出力（`9V_A` の 1/2 ± 2%） |

### 1.2 USB-C PD 9V / DC 9V 入力 OR 保護確認

1. DC 9V を外し、USB-C PD 9V 対応モバイルバッテリーまたは PD アダプタを接続する。`CH224K` が 9V をネゴシエーションし、`V_BUS_9V` が **8.20 V 〜 8.85 V**、各レールが上表の合格範囲に入ることを確認する。
2. USB-C PD 接続中、DC 9V ジャック端子に逆流電圧が出ていないこと（`< 0.3 V`）を確認する。逆（DC 9V のみ接続時の USB-C VBUS）も同様に確認する。
3. 3 分間通電し、`TA4805S`、`NJM2845DL1-33`、DC-DC、`SB540` に指で触れて異常発熱（60 ℃ 超）がないことを確認する。

## Stage 2: Board 1 クロック＆アナログ／ADC／DAC 確認

**前提**: 電源を OFF にして残りの DIP IC（`U4`, `U5` `MCP6022-I/P`, `U7` `NJM4556AD`）を向きに注意して実装し、Board 2 未接続のまま再通電する。

### 2.1 マスタークロック＆ I2S 同期クロック確認

オシロスコープ（10× プローブ、GND スプリング推奨）またはロジックアナライザで以下を測定する。

| 測定ポイント | 信号名 | 合格基準 |
| :--- | :--- | :--- |
| `U1 (PCM1808 #1)` Pin 6 (`SCKI`) / `U2` Pin 6 | `MCLK_12M288` | **12.288 MHz ± 50 ppm**、0〜3.3 V CMOS 方形波（`33 Ω` 抵抗後） |
| `U1` Pin 8 (`BCK`) / `J_SIG` Pin 1 | `I2S_BCK` | **3.072 MHz**（64fs、Master 出力） |
| `U1` Pin 7 (`LRCK`) / `J_SIG` Pin 3 | `I2S_LRCK` | **48.000 kHz**（fs、Duty 約 50%、Master 出力） |
| `U2 (PCM1808 #2)` Pin 7, 8 | `LRCK`, `BCK` | `U1` と同一波形が入力されていること（`MD0=L, MD1=L` Slave） |
| `U3 (PCM5102A)` Pin 18 (`LDOO`) / Pin 5 (`VNEG`) | 内部電源 | `LDOO`: **1.75 〜 1.95 V**、`VNEG`: **−3.4 〜 −3.1 V**（チャージポンプ正常） |

> **確認事項**: `J_SIG` コネクタのいずれのピンにも `12.288 MHz` が現れていないこと（MCLK は Board 1 内完結）。

### 2.2 初期ミュート・トゥルーバイパス安全状態確認

Board 2 未接続（`J_SIG` 制御ピンオープン）状態で以下を確認する。

1. `U3 (PCM5102A)` Pin 17 (`XSMT`) の電圧が **`< 0.4 V`（LOW＝ソフトミュート有効）** であること。
2. `Q1 (2SC1815)` ベース電圧が **`< 0.2 V`（LOW＝リレー OFF）** であること。
3. テスター導通レンジで `JACK_IN1 (Tip)` ⇔ `JACK_OUT_L (Tip)` 間が **`< 1.0 Ω`（機械トゥルーバイパス直結）** であること。

### 2.3 3ch 入力バッファ＆フォト MOS PAD 確認

1. `J_SIG` Pin 11 (`CTRL_RELAY`) に 3.3 V を印加（または仮ジャンパ）し、リレー `K1` が「カチッ」と動作して `IN1` → `CH1_BUF_IN` に切り替わることを確認する。
2. `IN1`、`IN2`、`IN3` に 1 kHz / 100 mVrms（約 283 mVpp）の正弦波を入力し、`U4A (Pin 1)`、`U4B (Pin 7)`、`U5A (Pin 1)` の出力が **DC バイアス 2.50 V ± 0.05 V、AC 利得 0 dB ± 0.5 dB** で歪みなく出力されることを確認する。
3. `J_SIG` Pin 13 (`CTRL_PAD1`) / Pin 14 (`CTRL_PAD2`) / Pin 15 (`CTRL_PAD3`) に 3.3 V を印加した際、対応するチャンネルの振幅が **`-12.7 dB ± 0.5 dB`（約 0.233 倍）** に減衰し、かつ **DC バイアス（2.50 V）に段差が生じない** ことを確認する。

## Stage 3: Board 2 単体＆ハーネス接続確認

**前提**: Board 1 とは未接続の状態で、まず Board 2 単体を検証する。

### 3.1 RP2040-Zero 単体テスト・ビルド＆書き込み

1. 開発 PC または Pi 4B 上でホスト単体テストを実行し、全項目 PASS を確認する。

```bash
gcc -std=c11 -Wall -Wextra -Werror -DMIGRY_HOST_TEST \
  -Ifirmware/rp2040_main/include -Ifirmware/rp2040_main/src \
  firmware/rp2040_main/tests/host_test.c \
  firmware/rp2040_main/src/usb_descriptors.c \
  firmware/rp2040_main/src/i2s_audio.c \
  firmware/rp2040_main/src/cobs_uart.c \
  firmware/rp2040_main/src/mcp23017_io.c \
  firmware/rp2040_main/src/led_strip.c \
  firmware/rp2040_main/src/ips_display.c \
  -o /tmp/migry_rp2040_host_test && /tmp/migry_rp2040_host_test
```

2. `firmware/rp2040_main` を Pico SDK でビルドし、RP2040-Zero の `BOOT` ボタンを押しながら USB-C 接続 → `RPI-RP2` ドライブへ `build/migry_rp2040_main.uf2` をコピーする。
3. Board 2 へ 5.0 V 給電し、`3V3_D`（RP2040 内蔵 LDO 出力）が **3.23 V 〜 3.37 V**、Board 2 ロジック消費電流（LED 消灯時）が **120 mA 未満** であることを確認する。

### 3.2 MCP23017 (`0x20`)・スイッチ・37 球 LED・IPS 確認

1. **MCP23017 応答確認**: Pi 4B（または USB-UART 変換器、460800 bps 8N1）で `UART0 (GP0/1)` から 1 Hz で送信される `ACK_HEALTH (0x02)` を受信し、`hw_flags` の **bit2 (`MIGRY_HW_MCP23017_OK`) = 1**、**bit3 (`MIGRY_HW_IPS_READY`) = 1**、**bit4 (`MIGRY_HW_LED_ACTIVE`) = 1** を確認する。
2. **スイッチ入力確認**: `SW1〜SW8`（`GPA0..6`, `GPB0`）および `REC`（`GPB1`）を 1 つずつ短押し・600 ms 以上長押しし、`0x01 INPUT_EVENT` の `key_id`（`0..8`）と `event_type`（`0x01 PRESS` / `0x02 RELEASE` / `0x03 LONG_PRESS`）がチャタリングなく送信されることを確認する。
3. **37 球 WS2812B 輝度上限確認**: `H_LED` を接続し、全 37 球（外周 24＋SW 8＋PAD 4＋L/R 1）が色ズレなく点灯することを確認する。ファームウェアの輝度リミッタ（上限 50% = 128/255）有効状態で、`5V_D` の LED 消費電流が **900 mA 以下**、電圧ドロップが **0.15 V 以内** であることを確認する。
4. **2.0" ST7789V IPS 4 ページ表示確認**: `STATE_SYNC (0x10)` の `ips_page` を `0` (PLAY) → `1` (METER) → `2` (TUNER) → `3` (SYS) と切替え、全 4 ページが文字欠け・反転なく描画されることを確認する。

### 3.3 基板間＆オフボードハーネス結線確認（無通電で実施）

すべての電源を切った状態で以下を結線し、ピン 1 の向き・極性を目視確認する。

- [ ] `H_B2B_PWR`（`J_PWR` 4P JST-XH, AWG20〜22, 100 mm 以内）: Pin 1, 2 = `5V_D`、Pin 3, 4 = `PGND`
- [ ] `H_B2B_SIG`（`J_SIG` 2×8 16P フラット, 150 mm 以内）: 赤線（Pin 1 = `I2S_BCK`）が Board 1 / Board 2 両側で一致
- [ ] `H_PI_USB`（Pi USB 2.0 ⇔ RP2040-Zero USB-C, 10〜15 cm）: **5V (VBUS) 線が未接続のデータ専用ケーブル**（または逆流防止済み）であり、`5V_D` と衝突しないこと
- [ ] `H_PI_GPIO`（Board 2 ⇔ Pi 40P ヘッダ）: Pin 2,4=`5V_D`、Pin 6,9,14,20=`DGND`、Pin 8(`GPIO14` TX)→RP2040 `GP1`、Pin 10(`GPIO15` RX)←RP2040 `GP0`、Pin 11=`GPIO17`(BLE)、Pin 13=`GPIO27`(Wi-Fi)

## Stage 4: Pi 4B OS＆Step 1 UAC1 30 分 `XRUN=0` 耐久試験

### 4.1 Pi 4B OS 基盤チェック

`pi_os/setup/README.md` に従い `setup_migry_os.sh` を実行・再起動後（この段階では `overlayfs` はまだ無効のままでよい）、SSH で以下を確認する。

```bash
# 1) CPU 2,3 隔離とシリアルコンソール無効化
cat /proc/cmdline                      # isolcpus=2,3 あり / console=serial0, ttyAMA0 なし
cat /sys/devices/system/cpu/isolated   # -> 2-3

# 2) PL011 UART0 (/dev/serial0 -> ttyAMA0) と serial-getty 無効確認
ls -l /dev/serial0 /dev/ttyAMA0
systemctl is-active serial-getty@ttyAMA0.service serial-getty@serial0.service || true  # inactive

# 3) /data マウントと初期 JSON 確認
df -h /data
ls -la /data /data/presets

# 4) 無線 3 段スライド SW 動作確認 (GPIO17=BLE, GPIO27=Wi-Fi)
sudo systemctl status migry-wireless-sw.service --no-pager
rfkill list
nmcli con show --active                # Wi-Fi 段で migry-ap が有効
```

### 4.2 ALSA `migry` 認識＆30 分 `XRUN=0` 耐久試験

1. RP2040-Zero（Step 1 検証ファームまたは本番ファーム）を接続した状態で ALSA デバイスを確認する。

```bash
aplay -l | grep -i migry
arecord -l | grep -i migry
```

2. `pi_os/step1_soak_test/` の 30 分連続耐久試験を実行する（48 kHz / `S24_3LE` / 3in・2out、CPU 2 固定、擬似負荷込み）。

```bash
cd pi_os/step1_soak_test
./run_soak_test.sh --device hw:CARD=migry,DEV=0 --period 64 --periods 2 --duration 1800 --cpu 2
```

3. **合格基準**:
   - 終了コード **`0`**（`STATUS=PASS`）
   - **`CAP_XRUN=0`** かつ **`PLAY_XRUN=0`**（`TOTAL_XRUN=0`）
   - 往復レイテンシ **10.0 ms 以下**（目標 6〜9 ms）
   - 聴感上クリック音・プチノイズ・ドロップアウトがゼロであること

## Stage 5: 本番フルスタック結合試験（RP2040 + `migry-dsp` + `migry-ctrl` + `web_ui`）

`migry-dsp`（`/usr/local/bin/migry-dsp`）および `migry-ctrl`（`/usr/local/bin/migry-ctrl`）を配置し、3 つの systemd サービス（`migry-wireless-sw`, `migry-dsp`, `migry-ctrl`）を起動した状態で実施する。

### 5.1 自動診断スクリプト実行（`migry_bringup_check.py`）

```bash
python3 scripts/migry_bringup_check.py
```

- **合格基準**: 全 7 チェック項目（Kernel `isolcpus=2,3`、PL011 UART0、`/data`＋JSON、ALSA `migry`、`migry-dsp` SHM `0x4D475259` & UDS `get_status`、`migry-ctrl` HTTP `/api/health` & `/api/presets`、`systemd` 3 サービス）がすべて **`PASS`**、終了コード **`0`**。

### 5.2 Wi-Fi AP 接続＆PWA 操作試験

1. 左側面奥の無線 3 段スライドスイッチを **Wi-Fi 段** に切り替え、スマホまたは PC から SSID **`migry-ap`**（初期 PSK: `migryv600`）へ接続する。
2. ブラウザで **`http://migry.local`**（または **`http://192.168.4.1`**）を開き、以下を確認する。
   - **PLAY タブ**: パッチ番号・パッチ名・8 フットスイッチ状態・20 Hz レベルメーターがリアルタイムに連動すること。
   - **EDIT タブ**: `CH1`（NAM/IR/FX0〜3）、`CH2`、`CH3`、`Master` のパラメータ変更が即座に音と `revision` に反映されること。
   - **FILES タブ**: プリセット保存（`POST /api/presets/002/save`）、`.nam` アップロード（`POST /api/files/nam`）、44.1 kHz IR `.wav` アップロード（`POST /api/files/ir` → 48 kHz/24-bit モノラル自動変換）が成功し、モデル切替時に 15 ms クロスフェードでクリック音なく切り替わること。

### 5.3 3ch 実音出力＆ポップノイズなしバイパス切替試験

1. **CH1（ギター／ベース）**: IN1 に接続し、PAD OFF/ON（`-12.7 dB`）、NAM、IR、FX0（Comp）〜FX3（Delay/Reverb）、チューナー（IPS Page 2）を確認する。
2. **CH2（ボーカル／アコギ）**: IN2 に接続し、3-Band EQ・FX3 Send・Pan・Level が CH1 と独立動作することを確認する。
3. **CH3（Aux／バッキング）**: IN3 に接続し、3-Band EQ・Level が独立動作することを確認する。
4. **出力系統**: Line Out L/R（初期 `-6 dB` 補正で過大出力にならないこと）および Phones 出力の両方で歪み・発振・デジタルノイズ（ジー／ピー音）がないことを確認する。
5. **ポップノイズなしバイパス切替**: 音を出した状態でフットスイッチ **SW8（BYPASS）** を 10 回連続で踏む。`migry-ctrl` が **`XSMT=LOW`（ソフトミュート）→ リレー `K1` 切替 → `XSMT=HIGH`** のシーケンスを実行し、アンプ／ヘッドホンから大きなポップノイズが出ずにトゥルーバイパス⇔エフェクト ON が切り替わることを確認する。

### 5.4 3000 ms ウォッチドッグ安全退避テスト

Pi 4B のハングや UART 断線時に音切れ・爆音を防ぎ、自動的に機械トゥルーバイパスへ退避することを実証する。

1. エフェクト ON 状態（`RELAY=HIGH`, `XSMT=HIGH`）でギター音が出ている状態で、Pi 上で以下を実行する（または UART ケーブルを抜線）。

```bash
sudo systemctl stop migry-ctrl.service
```

2. **合格基準**:
   - 停止から **3000 ms 以内** に RP2040 がタイムアウトを検出し、自動的に **`XSMT=LOW`（DAC ミュート）** および **`RELAY=LOW`（リレー OFF＝トゥルーバイパス）** へ遷移すること。
   - ギター原音がトゥルーバイパス経由で途切れず（爆音・発振なく）出力されること。
3. 復帰確認：`sudo systemctl start migry-ctrl.service` を実行し、数秒以内に `STATE_SYNC (0x10)` を受信して通常エフェクト動作へ自動復帰すること。

### 5.5 本番ロック＆電源ブチ切り 10 回耐久テスト

1. `overlayfs` を有効化して OS 領域を Read-Only ロックする。

```bash
sudo ./pi_os/setup/setup_migry_os.sh --enable-overlay
sudo reboot
```

2. 再起動後、マウント状態を確認する。

```bash
mount | grep ' / '       # overlay であること
mount | grep ' /data '   # ext4 (rw,noatime...) であること
```

3. 以下のサイクルを **10 回連続** で実施する。
   - PWA からパラメータを変更し、プリセット保存（Atomic Write）を実行する。
   - 保存完了直後（または演奏中）に、シャットダウン操作なしで **電源丸スイッチ `SW_PWR` を OFF**（または USB-C PD ケーブルを抜線）する。
   - 3 秒待機後、電源を再投入する。
4. **合格基準（10 回すべて）**:
   - 電源断・再投入時にアンプ／ヘッドホンから大きなポップノイズが出ないこと。
   - 再投入から **15 秒以内** に `migry-dsp` / `migry-ctrl` が起動し、`python3 scripts/migry_bringup_check.py` が全項目 `PASS` となること。
   - `/data/system.json` および `/data/presets/*.json` が破損せず正常ロードされること（保存途中の強制断でも `.bak` から自動復旧すること）。

## Stage 6: 最終 MVP 合否判定チェックリスト

全項目が **PASS** となった時点で **migry v6.0 Phase 1（MVP）完了** と判定する。

| No. | カテゴリ | 検証項目 | 合格基準（数値・条件） | 実測値 | 判定 |
| :---: | :--- | :--- | :--- | :--- | :---: |
| 1 | 電源（Board 1） | 全電源レール電圧 | `5V_D`: 4.90〜5.15 V / `5V_A`: 4.90〜5.10 V（5.5 V 厳守）/ `3V3_A`: 3.23〜3.37 V / `VREF_2V5`: 2.45〜2.55 V | | `[ ] PASS` |
| 2 | 電源保護 | USB-C PD 9V / DC 9V OR 保護 | 単独・同時接続ともに正常動作、逆流 `< 0.3 V`、異常発熱なし（`< 60 ℃`） | | `[ ] PASS` |
| 3 | クロック | マスター＆I2S クロック | `SCKI`: 12.288 MHz ± 50 ppm / `BCK`: 3.072 MHz / `LRCK`: 48.000 kHz / `J_SIG` に MCLK なし | | `[ ] PASS` |
| 4 | アナログ | 3ch 入力バッファ＆PAD | CH1〜3 利得 0 dB ± 0.5 dB、PAD ON 時 `-12.7 dB ± 0.5 dB`（DC 段差なし） | | `[ ] PASS` |
| 5 | Board 2 I/O | RP2040 / MCP23017 / IPS / LED | `0x20` 応答・SW1〜8/REC デバウンス OK・IPS 4 ページ描画・37 球 LED 輝度上限 50%（`< 900 mA`） | | `[ ] PASS` |
| 6 | UAC1 耐久 | Step 1 30 分連続試験 | `CAP_XRUN=0`, `PLAY_XRUN=0`（1800 秒連続）、クリック音ゼロ | | `[ ] PASS` |
| 7 | レイテンシ | オーディオ往復遅延 | **10.0 ms 以下**（目標 6〜9 ms） | | `[ ] PASS` |
| 8 | 自動診断 | `migry_bringup_check.py` | 全 7 項目 `PASS`、終了コード `0` | | `[ ] PASS` |
| 9 | Web UI | `migry-ap` & PWA 3 タブ | `http://migry.local` 到達、20 Hz メーター、プリセット保存、`.nam`/IR アップロード＆ 15 ms クロスフェード切替 | | `[ ] PASS` |
| 10 | 実音出力 | 3ch 独立動作＆出力系統 | CH1 (NAM/IR/FX4段)・CH2・CH3 独立動作、Line Out L/R & Phones 正常、デジタルノイズなし | | `[ ] PASS` |
| 11 | 安全性 | バイパス切替＆ポップノイズ | SW8 切替・起動・電源断でポップノイズなし、電源 OFF 時に IN1⇔OUT_L `< 1.0 Ω` 直結 | | `[ ] PASS` |
| 12 | 安全性 | 3000 ms ウォッチドッグ退避 | `migry-ctrl` 停止後 3000 ms 以内に `XSMT=LOW` & `RELAY=LOW` 退避、再起動で自動復帰 | | `[ ] PASS` |
| 13 | 信頼性 | 電源ブチ切り 10 回耐久 | `overlayfs` (RO) + `/data` (RW) で 10/10 回破損ゼロ、毎回 15 秒以内起動 | | `[ ] PASS` |
| 14 | 筐体・運用 | 内蔵モバイルバッテリー稼働 | 筐体組立・放熱口 `Y < 59 mm` 確保、バッテリー単体で熱暴走なく安定連続稼働 | | `[ ] PASS` |
