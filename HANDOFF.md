# migry v6.0 引き継ぎ書・今後の TODO（AI モデル／開発者向けハンドオフ）

本ドキュメントは、別の AI モデルや開発者が **migry v6.0** の開発・実機製作・Phase 2/3 拡張をゼロから迷わず引き継ぐための正本サマリです。作業を始める前に本書と関連正本ドキュメントを確認してください。

- **更新日**: 2026-12-14
- **現在ステータス**: **Phase 1 MVP（Step 1〜6）全完了・全自動監査 PASS**
- **リポジトリ**: `https://github.com/minetan1229/migry`（`main` ブランチ）

## 1. 確定アーキテクチャ（絶対に変更しない正本仕様）

| レイヤ | 確定仕様 | 正本ファイル |
| :--- | :--- | :--- |
| **メイン CPU** | **Raspberry Pi 4B**（1GB/2GB、64-bit Raspberry Pi OS Lite aarch64、USB-A xHCI ホスト）※Pi Zero 2 W / 32-bit / `dwc2` へ戻さないこと | `docs/REQUIREMENTS.md` |
| **I/O コプロセッサ** | **RP2040-Zero**（側面 20 ピンのみ使用、底面 SMD パッド未使用）。Core 0＝USB UAC1＋PIO0 I2S Slave、Core 1＝UART0 COBS＋MCP23017＋SPI1 IPS＋PIO1 37 LED | `docs/WIRING_NETLIST.md`, `firmware/rp2040_main/include/migry_config.h` |
| **音声経路（Option A）** | USB 1.1 Full-Speed UAC1 3in/2out（`48 kHz / 24-bit S24_3LE`、204 バイト記述子、Product `"migry"`、10.14 Explicit Async Feedback）。Board 1 `12.288 MHz` XO → `PCM1808 #1`（256fs Master）で完全同期 | `docs/WIRING_NETLIST.md`, `firmware/rp2040_main/src/usb_descriptors.c` |
| **Pi ソフトウェア** | 2 プロセス分離：`migry-dsp`（C++17 / `SCHED_FIFO` prio 80 / `isolcpus=2,3`）＋ `migry-ctrl`（Python 3 標準ライブラリのみ・pip 依存ゼロ）＋ `web_ui`（外部 CDN ゼロの完全オフライン PWA） | `docs/PROTOCOL.md`, `software/` |
| **IPC 契約** | ① POSIX 共有メモリ `/dev/shm/migry_rt`（704 B、Magic `0x4D475259`、SeqLock、`params[128]`） ② Unix ドメインソケット `/run/migry-dsp.sock`（NDJSON JSON-RPC：`load_nam` / `load_ir` / `set_bypass` / `get_status`） | `docs/PROTOCOL.md`, `software/migry_dsp/include/migry_shm_ipc.h`, `software/migry_ctrl/migry_ctrl/dsp_bridge.py` |
| **Pi ⇔ RP2040 通信** | UART0（PL011 `GPIO14/15` ⇔ `GP1/0`、460800 bps 8N1）、COBS＋CRC8-SMBUS（多項式 `0x07`、初期値 `0x00`）。`0x01 INPUT_EVENT`（3B）、`0x02 ACK_HEALTH`（4B）、`0x10 STATE_SYNC`（23B）、`0x11 METER_TICK`（8B）、3000 ms ウォッチドッグ | `docs/PROTOCOL.md`, `firmware/rp2040_main/src/protocol.h`, `software/migry_ctrl/migry_ctrl/cobs_uart.py` |
| **永続化＆電源断耐性** | OS は `overlayroot` で Read-Only 化、ユーザーデータは第 3 パーティション `/data`（`LABEL=MIGRY_DATA`）へ分離し Atomic Write＋`.bak` 自動復旧 | `pi_os/setup/setup_migry_os.sh`, `software/migry_ctrl/migry_ctrl/store.py` |
| **筐体・電源** | `250 × 165 × 70 mm`（3D プリント＋2.0 mm A5052 アルミ裏打ち＋3.0 mm ウォルナット天板）。USB-C PD 9V（`CH224K`）＋DC 9V OR 入力＋内蔵バッテリー室（`105 × 70 × 20 mm`） | `docs/ENCLOSURE_SPEC.md`, `hardware/enclosure/` |

## 2. 厳守すべき既知の罠・監査済み不変条件（再発禁止）

引き継ぎ先モデルは以下の 6 点を**絶対に壊さない**こと：

1. **RP2040 UAC1 ビルド時の TinyUSB バージョン（最重要）**
   - `firmware/step1_uac1_test/` および `firmware/rp2040_main/` のビルドには **TinyUSB `>= 0.20.0`** が必要です（`-DPICO_TINYUSB_PATH=<path>` で指定）。
   - `pico-sdk` 2.3.1 同梱の古い TinyUSB 0.18.0 では `.uf2` のコンパイル自体は通りますが、実機接続時に UAC1 列挙が失敗します。
2. **RP2040（Cortex-M0+ / ARMv6-M）の atomic 制約**
   - RP2040 は `LDREX`/`STREX` 非対応のため、実機ビルド経路（`#ifndef MIGRY_HOST_TEST`）で `<stdatomic.h>` の RMW 命令（`compare_exchange` / `fetch_or` 等）を使うと `__atomic_*_4` 未定義リンクエラーになります。現行の `hardware/sync.h` スピンロック実装を維持してください。
3. **ハードウェア電気監査 4 大不変条件（`hardware/kicad/verify_pcb_netlist.py` で機械検証済）**
   - `PCM1808 #1` は **256fs Master（`MD0=H, MD1=H, FMT=L`）**、`PCM1808 #2` は Slave（`VINR=VREF_2V5`）、`12.288 MHz` 発振器は Board 1 ローカル配置。
   - `PCM5102A` は `SCK=DGND`、`XSMT` は `2.2 kΩ` 直列＋`10 kΩ` プルダウンのみ（**`1 µF` コンデンサは禁止**）。
   - Board 1 ⇔ Board 2 の `J_SIG`（16P）I2S 5 信号線には `150 Ω` 直列または `SN74AXC4T774` の逆流防止ガード必須、偶数ピン（2,4,6,8,10,16）は `DGND` シールド。
   - `MCP23017`（`0x20`）は Rev.D エラッタ対策で `GPA7`/`GPB7` を出力専用とし、起動時は必ず `OLAT=0x00`（`XSMT=LOW`, `RELAY=LOW`, `PAD1..3=LOW`）を `IODIR` より先に書き込むこと。
   - `MCP6022-I/P` は絶対最大定格 5.5 V のため必ず `5V_A` 駆動、`TA4805S` はピン配列 `1:IN, 2:OUT, 3:GND`＋出力 `33 µF` 電解コンデンサ必須、`3V3_D` は RP2040 内蔵 LDO 単独供給、`GP13=IPS_RES`（`CS=DGND`）。
4. **SHM `params[128]` の C++ / Python 完全一致**
   - `software/migry_dsp/include/migry_shm_ipc.h` と `software/migry_ctrl/migry_ctrl/dsp_bridge.py` のインデックス対応を必ず 1:1 に保つこと（特に `params[11]`＝CH1 ノイズゲート閾値は既定値 `-96.0 dB`、`0.0` にするとギター音がミュートされます）。
5. **UAC1 耐久試験の ALSA 周期調整**
   - `pi_os/step1_soak_test/uac1_soak.c` で既定 `--period 64 --periods 2` で XRUN が出る場合、USB 1.1 FS（48 samples/ms）境界に合わせて `--period 48` / `96` または `--periods 3` を試すこと。
6. **リポジトリ衛生**
   - `__pycache__` や `.pyc`、ビルド成果物をコミットしないこと。変更後は必ず下記セクション 3 の全自動テストを走らせてから push すること。

## 3. 作業開始前・変更後のベースライン検証コマンド（一括 PASS 確認）

リポジトリルートで以下を実行し、すべて PASS することを確認してから作業・コミットしてください。

```bash
# 1. 筐体 DXF ＆ 数値クリアランス検証 (5/5 PASS)
python3 hardware/enclosure/generate_dxf_and_specs.py --out-dir hardware/enclosure/dxf --verify

# 2. Board 1 / Board 2 ネットリスト ＆ JLCPCB BOM ERC (32/32 PASS)
python3 hardware/kicad/verify_pcb_netlist.py

# 3. Pi 4B ブリングアップ診断 CLI モック検証 (7/7 PASS)
python3 scripts/migry_bringup_check.py --mock

# 4. RP2040 本番ファーム ホスト側 C11 単体テスト (0 warnings, ALL PASS)
gcc -std=c11 -Wall -Wextra -Werror -DMIGRY_HOST_TEST \
  -Ifirmware/rp2040_main/include -Ifirmware/rp2040_main/src \
  firmware/rp2040_main/tests/host_test.c \
  firmware/rp2040_main/src/usb_descriptors.c \
  firmware/rp2040_main/src/i2s_audio.c \
  firmware/rp2040_main/src/cobs_uart.c \
  firmware/rp2040_main/src/mcp23017_io.c \
  firmware/rp2040_main/src/led_strip.c \
  firmware/rp2040_main/src/ips_display.c \
  -o /tmp/migry_rp2040_test && /tmp/migry_rp2040_test && rm -f /tmp/migry_rp2040_test

# 5. Pi 4B C++17 DSP エンジン単体テスト (55/55 PASS)
cmake -S software/migry_dsp -B /tmp/migry_dsp_build -DCMAKE_BUILD_TYPE=Release && \
  cmake --build /tmp/migry_dsp_build -j && \
  ctest --test-dir /tmp/migry_dsp_build --output-on-failure && \
  rm -rf /tmp/migry_dsp_build

# 6. Pi 4B Python 制御デーモン単体テスト (11/11 PASS)
python3 -m unittest discover -s software/migry_ctrl/tests -v

# 7. Web UI JS ＆ Pi OS セットアップ構文チェック
node --check software/web_ui/app.js && node --check software/web_ui/sw.js
bash -n pi_os/setup/setup_migry_os.sh
```

## 4. 今後の TODO リスト（優先度順）

### Track A：実機製作・ブリングアップ（Phase 1 MVP 実機完成）
- [ ] **A-1. 手元検証（基板発注前の最優先）**
  - Raspberry Pi 4B（1GB/2GB）＋ RP2040-Zero を用意。
  - `firmware/step1_uac1_test/` を **TinyUSB >= 0.20.0**（`-DPICO_TINYUSB_PATH=...`）でビルド＆書込し、`pi_os/step1_soak_test/` で **30 分 `XRUN = 0`** を実機確認。
- [ ] **A-2. KiCad 8 基板設計仕上げ＆JLCPCB 発注**
  - `hardware/kicad/board1_analog/{board1_netlist.json,bom_jlcpcb.csv}` および `board2_digital/` を元に KiCad 8 回路図（`.kicad_sch`）と PCB（`.kicad_pcb`）を作成（`hardware/kicad/README.md` の 4 層ケルビン GND 分割・`12.288 MHz` 配線ルール厳守）。
  - ガーバー／ドリル出力 → JLCPCB 発注。
- [ ] **A-3. 部品調達＆筐体製作**
  - `docs/BOM_AND_PROCUREMENT.md` に沿って電子部品・メカ部品を調達（Pi 4B 込み総額目安：約 2.5〜3.2 万円）。
  - `hardware/enclosure/migry_v6_enclosure.scad` から各 `PART` を STL 出力して 3D プリント（PETG/ABS、壁 4 周、インフィル 25〜30% ジャイロイド、M3/M2.5 熱圧入インサート）。
  - `hardware/enclosure/dxf/` の 3 枚（ウォルナット 3mm・A5052 アルミ 2mm 裏打ち・Pi 4B 中棚）を CNC／レーザー加工。
- [ ] **A-4. 段階的火入れ＆総合テスト（`docs/INTEGRATION_TEST.md` 準拠）**
  - Stage 0（通電前短絡チェック）→ Stage 1（Board 1 単独電源）→ Stage 2（`12.288 MHz`・`PCM1808 #1` Master・`XSMT`/`RELAY` 確認）→ Stage 3（Board 2 RP2040 本番ファーム書込・MCP23017・37 LED・IPS 確認）。
  - Stage 4〜6：Pi 4B 64-bit OS Lite 導入 → `pi_os/setup/setup_migry_os.sh` → `migry-dsp`（`libasound2-dev` 有効ビルド）＆ `migry-ctrl` 配置 → `scripts/migry_bringup_check.py` 全項目 PASS → `migry-ap`（`http://migry.local`）実音・バイパス・3000 ms ウォッチドッグ検証 → `--enable-overlay` で本番ロック。

### Track B：Phase 2 ソフトウェア拡張（MVP 稼働後または先行開発可）
- [ ] **B-1. `NeuralAmpModelerCore` 本体の実リンク**
  - 現在 `software/migry_dsp/src/dsp_blocks.cpp` には `.nam` ロード＆15 ms アトミッククロスフェードの `NamModel` フック（内部フォールバック飽和モデル）が実装済。
  - CMake `FetchContent` またはサブモジュールで `NeuralAmpModelerCore`（＋Eigen）をリンクし、実 `.nam` ファイル（WaveNet / LSTM）推論を接続する。Pi 4B（Cortex-A72）での CPU 使用率（目標 `< 60%` @ 48 kHz / 64–128 frames）をベンチマークする。
- [ ] **B-2. ステレオ WAV 録音（電源断ヘッダ自動復旧）**
  - `REC` 短押し（`MIGRY_KEY_REC` + `MIGRY_EVT_PRESS`）で `/data/recordings/YYYYMMDD_HHMMSS.wav` へ 48 kHz / 24-bit ステレオ録音（非 RT スレッドがロックフリーリングバッファから書き出し、`fdatasync` 定期実行）。
  - 電源ブチ切りで `RIFF`/`data` チャンクサイズが 0 のまま残った WAV を起動時にファイルサイズから自動修復するリカバリ処理を `migry-ctrl` に追加。
- [ ] **B-3. ステレオルーパー機能**
  - `REC` 長押し（`MIGRY_EVT_LONG_PRESS`）および LED モード `MIGRY_LED_MODE_REC_PULSE_1HZ` と連動した 1 トラック・ステレオルーパー（録音／再生／オーバーダブ／クリア）を `migry-dsp` に追加。

### Track C：Phase 3 ハードウェア／無線拡張
- [ ] **C-1. BLE リモコン（無線 3 段スイッチ BLE 位置）**
  - `pi_os/setup/migry-wireless-sw.py` が切り替える BLE 位置（`GPIO17=L, GPIO27=H`）で動作する GATT サービスを `migry-ctrl` 側へ追加し、スマホアプリ／BLE ペダルからのプリセット切替・パラメータ操作に対応。
- [ ] **C-2. 外部 EXP ペダル／FS 端子有効化**
  - RP2040-Zero の予約済み ADC ピン（`GP26–29`）を読み取り、`PROTOCOL.md` 拡張パケット（または `INPUT_EVENT` 拡張）で `migry-ctrl` → SHM へリアルタイム反映。

## 5. 別モデルへ引き継ぐ際の推奨プロンプト例

```text
https://github.com/minetan1229/migry を確認し、まずルート直下の HANDOFF.md を全文読んでください。
HANDOFF.md の「2. 厳守すべき既知の罠・監査済み不変条件」を絶対に破らない前提で、
「4. 今後の TODO リスト」の [例: Track B-1 NeuralAmpModelerCore の実リンク / Track A-2 KiCad 8 回路図作成] を進めてください。
変更後は HANDOFF.md セクション 3 の検証コマンドをすべて実行して PASS を確認してから報告してください。
```
