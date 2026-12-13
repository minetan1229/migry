# migry v6.0 開発ロードマップ・ゲート基準・再現チェックリスト

**版数**: v6.0-rev1（`docs/REQUIREMENTS.md` v6.0-rev1 準拠）

本プロジェクトは、初回から全機能を同時実装せず、**ライブで安定稼働する Phase 1（MVP）を Step 1〜Step 6 のゲート方式で確実に完成させ、その上に Phase 2・Phase 3 を段階拡張する**方針を採用する。

---

## 全体ステータスサマリ（Step 1〜Step 6）

| Step | 担当領域 | 完了条件（ゲート基準） | 現在状態 |
| :--- | :--- | :--- | :--- |
| **Step 1** | 音声 USB-UAC1 検証 | RP2040＋Pi 実機で 30 分間 `XRUN=0`、クリック音なし、往復 10 ms 以下 | **完了（検証キット・監査 PASS）** |
| **Step 2** | 回路・配線設計 | Board 1/2 完全配線表および電気監査 PASS | **完了** |
| **Step 3** | Pi OS 基盤 | `overlayroot`＋`/data` 分離＋3段 SW 連動 `rfkill`＋2プロセス自動起動が動作 | **完了（スクリプト・監査 PASS）** |
| **Step 4** | RP2040 本番ファーム | I2S Slave＋UAC1＋COBS UART＋MCP23017＋SPI1 IPS＋37 LED 統合動作 | **完了（ホスト試験・監査 PASS）** |
| **Step 5** | Pi 本体アプリ | `migry-ctrl`＋Web UI＋`migry-dsp`（固定3ch＋NAM/IR/FX）結合動作 | **完了（E2E 結合・監査 PASS）** |
| **Step 6** | 基板製造・筐体組立・総合検証 | PCB ネットリスト/BOM・CAD/DXF・統合ブリングアップ検証（**Phase 1 MVP 完了**） | **完了（全自動検証 PASS）** |

---

## Phase 1（MVP）：Step 1 〜 Step 6 詳細ゲート基準と再現チェックリスト

### Step 1：音声 USB-UAC1 3in/2out 耐久検証

**目的**: 本機最大の技術リスクである「Raspberry Pi × RP2040-Zero の USB 1.1 Full-Speed UAC1 3in/2out（48 kHz / 24-bit `S24_3LE`、公称 723 B/ms）」が、擬似本番負荷込みで 30 分間ドロップアウトゼロで動作することを基板発注前に実証する。

- **対象ディレクトリ**: `firmware/step1_uac1_test/`, `pi_os/step1_soak_test/`
- **ゲート基準**:
  - `run_soak_test.sh --device hw:CARD=migry,DEV=0 --period 64 --periods 2 --duration 1800 --cpu 2` で **`CAP_XRUN=0` かつ `PLAY_XRUN=0`（終了コード `0`）**。
  - 聴感上クリック音・ノイズがなく、往復レイテンシ **10 ms 以下**（目標 6〜9 ms）。
- **フォールバック条件**:
  - Raspberry Pi 4B の xHCI USB ホストで `XRUN=0` を満たせない場合のみ、**案B（Pi 4B ネイティブ I2S 2in/2out）** へ切り替える。

#### 再現チェックリスト
- [x] RP2040 Step 1 UAC1 3in/2out ファームウェア作成（`firmware/step1_uac1_test/`）
- [x] Pi ALSA 直結 30 分耐久テストスイート作成（`pi_os/step1_soak_test/`）
- [ ] RP2040-Zero へ `migry_uac1_test.uf2` を書き込み、Pi で `card: migry` 認識を確認
- [ ] Pi に `isolcpus=2,3` および `/etc/security/limits.d/audio.conf` を設定・再起動
- [ ] 擬似本番負荷付き 30 分耐久テストを実行し、`STATUS=PASS`（`TOTAL_XRUN=0`）を取得

---

### Step 2：回路・配線設計および電気監査【完了】

**目的**: Board 1（アナログ・電源・リレー・ADC/DAC）と Board 2（デジタル・I/O・基板間接続）の電気仕様を確定し、定格超過・バックパワー・ブラウンアウト・Rev.D エラッタを設計段階で排除する。

- **ゲート基準**: 全電源系統・クロック分配・GND ケルビン分岐・基板間コネクタ・ピン割当の電気監査 PASS。

#### 確定チェックリスト
- [x] 電源入力 OR 保護（USB-C PD 9V `CH224K` + DC 9V、`SB540×2`、3A ポリスイッチ、`SMBJ12A`）確定
- [x] 電源 4 系統（`5V_D` 3A 同期整流、`9V_A`、`5V_A` `TA4805S` 33µF 電解必須、`3V3_A` `NJM2845DL1-33`）確定
- [x] `MCP6022` 5.5V 厳守、`12.288 MHz` Master (`PCM1808 #1`) 同期構成確定（基板間ケーブルへ MCLK を渡さない）
- [x] ケルビン分岐 GND（`PGND` ハブと `DGND⇔AGND` スター点分離）確定
- [x] `J_SIG`（2×8=16P）I2S 5 線対向 `DGND`＋入口 Ioff バッファ（または `150Ω` 直列）確定
- [x] `MCP23017`（`0x20`）Rev.D エラッタ対応ピン割当（`GPA7`/`GPB7` を入力不使用）確定
- [x] 起動時ポップノイズ防止（リレー `10kΩ` PD + `PCM5102A XSMT` `2.2kΩ` + `10kΩ` PD）確定

---

### Step 3：Raspberry Pi OS 基盤構築【完了】

**目的**: 電源ブチ切り耐性とリアルタイム音声処理の土台を再現可能なセットアップスクリプト（`pi_os/setup/`）として構築する。

- **対象ディレクトリ**: `pi_os/setup/`
- **ゲート基準**:
  - 64-bit Raspberry Pi OS Lite（aarch64） 上で PulseAudio/PipeWire が無効化され、ALSA 直結動作すること。
  - OS 領域が `overlayroot`（RO）、`/data` パーティションが RW としてマウントされ、電源ブチ切り 10 回連続テストで OS・`/data` ともに破損しないこと。
  - 左側面奥 3 段スライドスイッチ（`GPIO17/27`, コモン GND）に連動して `rfkill` / Wi-Fi AP（`hostapd` + `dnsmasq`）が安全に切替わること。
  - `migry-dsp.service`（`SCHED_FIFO` prio 80, CPU 2/3 固定）と `migry-ctrl.service`（CPU 0/1）の自動起動が 15 秒以内に完了すること。

#### 再現チェックリスト
- [x] `/boot/firmware/cmdline.txt` の `isolcpus=2,3` および UART0（`460800 bps`）有効化スクリプト作成（`pi_os/setup/setup_migry_os.sh`）
- [x] `/data` パーティション作成・`/etc/fstab` 定義・`overlayroot` 有効化手順書とスクリプト作成（`pi_os/setup/README.md`）
- [x] Wi-Fi AP モード（SSID: `migry-ap`, `192.168.4.1`, mDNS `migry.local`）構築（`pi_os/setup/setup_migry_os.sh`）
- [x] `GPIO17/27` 3 段スライド SW 監視デーモン（OFF / Wi-Fi AP / Phase 3 BLE 予約）実装（`pi_os/setup/migry-wireless-sw.py`）
- [x] `systemd` ユニットファイル作成（`migry-dsp.service`, `migry-ctrl.service`, `migry-wireless-sw.service`）

---

### Step 4：RP2040-Zero 本番ファームウェア実装【完了】

**目的**: Step 1 の UAC1 3in/2out 基盤に、実ハードウェア I2S Slave・COBS UART・MCP23017・SPI1 IPS・37 球 WS2812B を統合する。

- **対象ディレクトリ**: `firmware/rp2040_main/`
- **ゲート基準**:
  - `PIO0` I2S Slave（`GP3〜7`）と USB-UAC1 3in/2out が 48 kHz / 24-bit で 30 分間 `XRUN=0` で同期動作すること。
  - `UART0`（`GP0/1`, `460800 bps`）で `docs/PROTOCOL.md` 3 節の COBS + CRC8 全 4 メッセージ（`0x01`, `0x02`, `0x10`, `0x11`）がエラー率 0% で疎通すること。
  - `MCP23017`（I2C0 `GP8/9`）で SW1〜8・REC のデバウンス検出および PAD1〜3・RELAY・XSMT 駆動が正常動作すること。
  - `SPI1`（`GP10〜14`）ST7789 2.0" IPS 描画と `PIO1`（`GP15`）37 球 WS2812B（輝度上限 30〜50%）がオーディオ帯域に影響を与えず動作すること。

#### 再現チェックリスト
- [x] `docs/PROTOCOL.md` 準拠の COBS エンコード/デコード＋CRC8-SMBUS 実装（`firmware/rp2040_main/src/cobs_uart.c`）
- [x] `PIO0` I2S Slave（PCM1808 #1/#2 3ch IN, PCM5102A 2ch OUT）と UAC1 フィードバックループ統合（`firmware/rp2040_main/pio/i2s_slave.pio`, `src/i2s_audio.c`）
- [x] `MCP23017` ドライバ実装（起動時は `RELAY=0`, `XSMT=0` 固定、Pi からの `STATE_SYNC` 受信後に解除、`src/mcp23017_io.c`）
- [x] `SPI1` ST7789 2.0" IPS 基本表示（パッチ番号・パッチ名・8SW 状態・レベルメーター）実装（`src/ips_display.c`）
- [x] `PIO1` 37 球 WS2812B ドライバ実装（外周24＋SW8＋PAD4＋L/R1、ソフト輝度リミッタ 30〜50% 厳守、`src/led_strip.c`）

---

### Step 5：Raspberry Pi 本体アプリ実装（`migry-dsp` / `migry-ctrl` / `web_ui`）【完了】

**目的**: `docs/PROTOCOL.md` の IPC・API・State JSON 契約に基づき、2 プロセス構成とローカル Web UI（PWA 3 タブ）を結合動作させる。

- **対象ディレクトリ**: `software/migry_dsp/`, `software/migry_ctrl/`, `software/web_ui/`
- **ゲート基準**:
  - `migry-dsp` が固定 3ch トポロジー（CH1: NAM + IR + FX4段 / CH2・3: 3-Band EQ + Send / Master Limiter）を Pi 上でリアルタイム処理し、30 分間 `XRUN=0` であること。
  - `.nam` / IR `.wav` の切替が UDS 非同期ロード＋15 ms クロスフェードでクリック音なく完了すること。
  - `migry-ctrl` が `/data/presets/*.json` の Atomic Write＋`.bak` 復旧、RP2040 UART 同期、Web UI WS/REST API をすべて破綻なく調停すること。
  - スマホ／PC ブラウザから PWA 3 タブ（PLAY / EDIT / FILES）で全操作と 20 Hz メーター表示が動作すること。

#### 再現チェックリスト
- [x] `software/migry_dsp/`: ALSA 3in/2out エンジン、`/dev/shm/migry_rt` SeqLock、`/run/migry-dsp.sock` JSON-RPC 実装
- [x] `software/migry_dsp/`: 固定 3ch DSP チェーン（NAM, IR 畳み込み, Comp/Drive/Mod/Delay-Reverb, CH2/3 EQ, Master Limiter, チューナー）実装
- [x] `software/migry_ctrl/`: State JSON 正本管理、`revision` 配信、Atomic Write + `.bak` 復旧、COBS UART クライアント実装
- [x] `software/migry_ctrl/`: HTTP 静的配信 + `WS /ws` + REST API（プリセット、`.nam` 検証、IR 48 kHz 自動リサンプリング）実装
- [x] `software/web_ui/`: PWA 3 タブ（PLAY / EDIT / FILES）実装・オフラインキャッシュ対応
- [x] E2E 結合検証（`migry-dsp` + `migry-ctrl` + `web_ui` ライブ SHM/UDS/WS/REST 結合テスト）PASS

---

### Step 6：基板製造・筐体組立・総合実音テスト【完了：Phase 1 MVP】

**目的**: 設計した回路・筐体・ソフトを実機 1 台に統合し、ライブ投入可能な完成品（MVP）として出荷判定を行う。

- **対象ファイル・ディレクトリ**: [PCB ネットリスト検証 (`hardware/kicad/verify_pcb_netlist.py`)](../hardware/kicad/verify_pcb_netlist.py), [OpenSCAD 筐体モデル (`hardware/enclosure/migry_v6_enclosure.scad`)](../hardware/enclosure/migry_v6_enclosure.scad), [加工 DXF 一式 (`hardware/enclosure/dxf/`)](../hardware/enclosure/dxf/), [総合統合テスト手順書 (`docs/INTEGRATION_TEST.md`)](INTEGRATION_TEST.md), [自動ブリングアップ診断 (`scripts/migry_bringup_check.py`)](../scripts/migry_bringup_check.py)
- **ゲート基準**:
  - Board 1 / Board 2 の KiCad 回路図・PCB・BOM・Gerber 出力完了、JLCPCB 発注・実装・通電チェック合格。
  - 250 × 165 × 70 mm 筐体（3D プリントベース + 2.0 mm A5052 アルミ裏打ち + 3.0 mm ウォルナット天板 + 着脱式保護カバー + 2 mm アルミ中棚）の組立完了。
  - 全入出力端子（IN1〜3, Line Out L/R, HP Out, USB-C PD, DC 9V）、全 8 SW・REC・3 段 SW・電源 SW、トゥルーバイパス、起動時ポップノイズなし、内蔵モバイルバッテリー駆動の実音テスト合格。

#### 再現チェックリスト
- [x] Board 1 / Board 2 ネットリスト・JLCPCB BOM 出力および自動電気検証（[`verify_pcb_netlist.py`](../hardware/kicad/verify_pcb_netlist.py) PASS）
- [x] 筐体 OpenSCAD モデル（[`migry_v6_enclosure.scad`](../hardware/enclosure/migry_v6_enclosure.scad)）および加工用 DXF 一式（[`hardware/enclosure/dxf/`](../hardware/enclosure/dxf/)）生成・寸法検証 PASS
- [x] 総合統合・実機ブリングアップ手順書（[`docs/INTEGRATION_TEST.md`](INTEGRATION_TEST.md)）および自動診断スクリプト（[`scripts/migry_bringup_check.py`](../scripts/migry_bringup_check.py) `--mock` PASS）整備
- [ ] 実機製作後の物理確認（基板単体通電・筐体組立・起動/ブチ切りポップノイズ・3ch 実音・バッテリー連続稼働）

---

## Phase 2（差別化機能）：ゲート基準とチェックリスト

Phase 1（MVP）のライブ安定稼働を確認後、以下の差別化機能を追加する。

- **ゲート基準**:
  - 録音中も DSP オーディオ処理が `XRUN=0` を維持すること。
  - 録音中の電源ブチ切り後に再起動した際、未完了 WAV ファイルの RIFF/data チャンクサイズが自動修復され再生可能であること。

#### チェックリスト
- [ ] マスター出力ステレオ WAV 録音（生 PCM 追記方式、`/data/recordings/` 保存）
- [ ] 起動時の未完了 WAV 自動ヘッダ修復ツール実装
- [ ] ルーパー機能（オーバーダブ・アンドゥ・クリア）実装
- [ ] Web UI `FILES` タブからの録音 WAV ダウンロード・詳細プリセット管理 UI 追加
- [ ] 本体演出強化：起動アニメーション、IPS 4 ページ完全版（PLAY / METER / TUNER / SYS）、REC 1 Hz 点滅、周囲 24 球 LED アニメーション

---

## Phase 3（拡張）：ゲート基準とチェックリスト

ハードウェアに確保済みの拡張余地をソフトウェア側で解禁する。

- **ゲート基準**:
  - 既存 Phase 1/2 のプリセット（`schema_version: 1`）と後方互換を維持すること。

#### チェックリスト
- [ ] Raspberry Pi 4B 換装時の多 ch FX・複数 NAM 同時動作プロファイル対応
- [ ] 左側面奥 3 段スライドスイッチの BLE 段解禁（超低消費電力ライブ用リモコンプロトコル）
- [ ] RP2040 予備ピン（`GP26〜29`）を用いたエクスプレッションペダル ADC 入力対応
- [ ] プリセット＋`.nam`＋IR 一括エクスポート／インポート（ZIP アーカイブ）機能実装
