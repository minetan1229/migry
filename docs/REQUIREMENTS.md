# migry v6.0 要件定義・システムアーキテクチャ仕様書

**版数**: v6.0-rev2（Raspberry Pi 4B 標準化・Step 1/2 電気監査反映済み）

**対象**: 自作3チャンネル独立マルチエフェクター / ニューラルアンプシミュレーター

**設計方針**: ハードウェアは拡張余地を持ったフルスペックの「器」として確定し、ソフトウェアは確実に完成させるための引き算設計（Phase 1〜3の段階リリース）を採用する。

## 1. プロジェクト概要とコンセプト

`migry v6.0` は、オープンなニューラルアンプモデル（`.nam`）、3系統の同時独立オーディオ入力、8フットスイッチ、および市販モバイルバッテリーによる無停電駆動を1台に統合したDIYマルチエフェクターである。

* **目標部品コスト**: 約 25,100〜31,600円（中古Pi 4B 1GB〜新品2GB・手持ちモバイルバッテリー＆無料3Dプリンタ利用前提）

* **コア差別化要素**: オープン `.nam` ネイティブ動作、3ch同時独立入力、電源抜けに強い内蔵バッテリー、8フットスイッチ＋IPS液晶＋37球LED、ローカルWeb UIによるOS非依存エディタ

## 2. 機能要件と段階リリース計画（Phase 分割）

初回から全機能を同時実装せず、ライブで安定稼働する **Phase 1（MVP）** を最優先で完成させる。

| 機能領域 | Phase 1（MVP：最優先） | Phase 2（差別化機能） | Phase 3（拡張） | 
| ----- | ----- | ----- | ----- | 
| **音声処理（DSP）** | 固定3chトポロジー（CH1: NAM+IR+FX4段 / CH2・3: EQ+Send / Master Limiter） | マスター出力のステレオWAV録音（生PCM追記＋自動ヘッダ修復）、ルーパー | Pi 4B換装時の多ch FX・複数NAM拡張 | 
| **操作・設定UI** | Wi-Fi AP ＋ ローカルWeb UI（PWA 3タブ：PLAY / EDIT / FILES） | Web UIからの録音WAVダウンロード、詳細プリセット管理 | 3段スイッチBLE段の解禁（超低消費電力ライブ用リモコン） | 
| **本体UI・演出** | 8SW切替、IPS基本表示、SW/PAD状態LED、機械トゥルーバイパス | 起動演出、IPS 4ページ完全版、REC 1Hz点滅、周囲LEDアニメーション | エクスプレッションペダルADC（予備ピン `GP26〜29`） | 
| **永続化・保護** | `overlayroot`（OS RO化）＋ `/data`（RW）Atomic Write＋`.bak`復旧 | 電源断時の未完了WAV自動ヘッダ修復 | プリセット一括エクスポート／インポート | 

## 3. 非機能要件（品質・安全・リアルタイム性）

| 項目 | 要件・目標値 | 実現手段 | 
| ----- | ----- | ----- | 
| **音声安定性** | 30分連続稼働で **XRUN = 0**（擬似負荷込み） | `SCHED_FIFO`（優先度80）、`isolcpus=2,3`、ALSA直結（PulseAudio/PipeWire不使用）、プロセス分離 | 
| **往復レイテンシ** | **10 ms 以下**（目標 6〜9 ms） | `48 kHz / 24-bit S24_3LE`、Period 64〜128 samples × 2、ロックフリー共有メモリ | 
| **電源ブチ切り耐性** | シャットダウン操作なしの電源OFFで破損しない | OS領域 `overlayroot`、`/data` パーティション分離、一時ファイル→`fsync`→`rename` のAtomic保存 | 
| **起動時ポップノイズ防止** | OS起動待ち10〜15秒間の原音維持・無音切替 | リレー駆動 `10kΩ` PD（起動時機械バイパス固定）＋ `PCM5102A XSMT` 起動時ミュート固定 | 
| **電源・電気安全性** | 定格超過・バックパワー・ブラウンアウト防止 | `MCP6022` 5.5V厳守、I2S `J_SIG` 跨ぎIoffバッファ（または`150Ω`直列）、LED輝度上限30〜50%＋`1000µF` | 

## 4. ソフトウェア＆アプリアーキテクチャ

### 4.1 責務分離（2プロセス構成＋DBレス）

* **`migry-dsp`（C++ / Rust、`SCHED_FIFO`、隔離CPUコア固定）**: ALSA 3in/2out入出力、固定3chミキサー、NAM/IR/FX演算、メーター計測のみを担当。ネットワーク・JSON・ファイル保存には一切触れない。

* **`migry-ctrl`（Go / Rust / Python の単一プロセス）**: **唯一の正本（Single Source of Truth）**。状態管理、ローカルWebサーバ（HTTP/WebSocket）、`/data/presets/*.json` のAtomic保存、RP2040とのUART通信を集約。

* **データ同期**: RP2040（SW押下）もWeb UIも `migry-ctrl` へ変更リクエスト（Command）を送信し、確定した新状態（`revision` 番号付き）を DSP・RP2040・Web UI へ一方向配信する。

### 4.2 プロセス間通信とストレージ構造

* **連続パラメータ／メーター**: 共有メモリ `/dev/shm/migry_rt`（`ParamBlock` `float[128]`＋SeqLock、`MeterBlock` ピーク/チューナー/CPU/XRUN）。

* **重いファイル切替（`.nam` / IR `.wav`）**: Unix Domain Socket（`/run/migry-dsp.sock`）経由で非リアルタイムスレッドが事前ロードし、オーディオスレッドで15 msクロスフェード差し替え。

* **ストレージ分離**:

  * OS領域（RO / `overlayroot`）: OS、バイナリ、静的Web UI

  * `/data/`（RW）: `system.json`, `presets/001.json` (+ `.bak`), `nam/`, `ir/`, `recordings/`

### 4.3 ローカルWeb UI（PWA 3タブ）と通信契約

* **PLAY**: 巨大パッチ切替、8フットスイッチ状態表示/操作、IN1〜3・OUTレベルメーター、チューナー

* **EDIT**: 固定3chスロット（CH1: PAD/Gain/NAM/IR/FX4段、CH2・3: PAD/Mute/Level/3-Band EQ/Send、Master）のスライダー編集

* **FILES / SYS**: `.nam` / IR `.wav` アップロード（48kHz自動リサンプリング）、プリセット保存・複製、CPU/温度/XRUN監視

* **API**: `WS /ws`（リアルタイム操作・20Hzメーター配信）、`GET /api/presets`、`POST /api/presets/:id/save`、`POST /api/files/nam`、`POST /api/files/ir`

### 4.4 Pi ⇔ RP2040 バイナリプロトコル

UART0（`460800 bps`）上で **COBSフレーミング + 終端 `0x00` + `CRC8`** を使用。IPS描画とLEDアニメーションはすべてRP2040側で完結させる。

| 方向 | MsgID | 名称 | 内容（サイズ） | 周期・契機 | 
| ----- | ----- | ----- | ----- | ----- | 
| `RP2040 → Pi` | `0x01` | `INPUT_EVENT` | `key_id`, `event_type`（SW1〜8, REC の押下/長押し） | 変化時のみ | 
| `RP2040 → Pi` | `0x02` | `ACK_HEALTH` | `last_seq`, ハードウェア状態フラグ | 1 Hz | 
| `Pi → RP2040` | `0x10` | `STATE_SYNC` | `seq`, `patch_id`, `sw_mask`, `pad_mask`, `relay`, `ips_page`, `led_mode`, `name(16B)` | 状態変化時（23 B） | 
| `Pi → RP2040` | `0x11` | `METER_TICK` | `in1〜3`, `out_l/r`, `tuner_note/cents`, `cpu_pct` | 20 Hz固定（8 B） | 

## 5. ハードウェア＆電気設計要件（監査済み確定仕様）

### 5.1 コンピュート＆音声パス（案A：USB-UAC1 3in/2out）

* **メインCPU**: Raspberry Pi 4B（1GB / 2GB、64-bit Raspberry Pi OS Lite、USB 2.0/3.0 xHCI ホスト）

* **I/Oコプロセッサ**: RP2040-Zero（**側面20ピンのみ使用**、裏面SMDパッド不使用）

* **USB音声仕様**: USB 1.1 Full-Speed UAC1、`48 kHz / 24-bit packed (S24_3LE)`、3ch IN（432 B/ms）＋ 2ch OUT（288 B/ms）＋ Explicit Feedback EP（3 B/ms）＝ 公称 723 B/ms（1023 B/ms枠内）

* **クロック同期**: Board 1 に外付け `12.288 MHz` 3.3V CMOS発振器を配置し、`33Ω` 経由で `PCM1808 #1`・`#2` へ分配。`PCM1808 #1` を **256fs Master（`MD0=H, MD1=H, FMT=L`）** とし、`PCM1808 #2`（Slave）・`PCM5102A`（`SCK=GND` 内部PLL）・`RP2040 PIO0`（Slave）を完全同期駆動する（`12.288 MHz` は基板間ケーブルに渡さない）。

* **フォールバック条件**: Pi 4B の独立 xHCI USB コントローラで 3in/2out UAC1 を安定駆動する。万一 Step 1 耐久テストで XRUN=0 を満たせない場合のみ案B（Pi 4B ネイティブ I2S 2in/2out）へ切り替える。

### 5.2 Board 1（アナログ・電源・リレー・ADC/DAC）主要仕様

* **電源入力**: USB-C PD 9V（`CH224K`）＋ DC 9V センターマイナスを `SB540×2` でOR接続 → 3Aポリスイッチ ＋ `SMBJ12A` → `V_BUS_9V`（約8.5V）

* **電源レギュレータ**:

  * `5V_D`: 5V/3A 同期整流降圧DC-DC（Pi・37 LED・リレーコイル用、推奨：`CH224K PG` で `EN` 制御）

  * `9V_A`: `V_BUS_9V` → `FB1` + `100µF/0.1µF`（`NJM4556AD`, `NJM2732D`）

  * `5V_A`: `TA4805S`（Pin1:IN, Pin2:OUT, Pin3:GND、出力 `33µF` 電解必須、`MCP6022×2`, `PCM1808×2 VCC`）

  * `3V3_A`: `NJM2845DL1-33`（Pin1:VIN, Pin2:GND, Pin3:VOUT、`PCM1808×2 VDD`, `PCM5102A`, `OSC1`）

* **GND設計（ケルビン分岐）**: DC-DC出力コンデンサGNDを親ハブ（`PGND`）とし、`J_PWR`/`J_SIG` のGNDはオーディオIC裏を通さず直接ハブへ接続。ADC/DAC直下の `DGND⇔AGND` 1点スター点は別枝でハブから分岐する。

* **アナログ入出力**:

  * 3ch入力: 1MΩ入力バッファ（`MCP6022-I/P` ×2、`5V_A`単電源）＋ フォトMOS PAD（`CPC1017N` / `AQY212EH` ×3、`560Ω`駆動、-12.7dB）

  * トゥルーバイパス: `941H-2C-5D`（5Vコイル、`5V_D`/`PGND`系）＋ `2SC1815`（`1.5kΩ`＋`10kΩ`PD）＋ `1N4148`

  * 出力: Line Out L/R（`PCM5102A`、`XSMT` に `2.2kΩ`直列＋`10kΩ`PD、初期ゲイン `-6dB` 補正）＋ Headphone Out（`NJM4556AD` 9V駆動）

### 5.3 Board 2（デジタル・I/O・基板間接続）主要仕様

* **基板間コネクタ**:

  * `J_PWR`（4P JST-XH）: `5V_D×2`, `PGND×2`（AWG20〜22極短配線）

  * `J_SIG`（2×8=16P ボックスヘッダ）: I2S 5線（奇偶で `DGND` 対向、Board 1側入口にIoffバッファ `SN74AXC4T774` 等または `150Ω` 直列）＋ 制御5線（`RELAY`, `XSMT`, `PAD1〜3`）

* **RP2040-Zero ピン割当**: `GP0/1` UART0（47Ω↔Pi）、`GP3〜7` PIO0 I2S Slave、`GP8/9` I2C0（4.7kΩ PU↔`MCP23017`）、`GP10〜14` **SPI1** IPS ST7789＋BL PWM、`GP15` PIO1 WS2812B（`74AHCT1G125`+`330Ω`）、`GP2, 26〜29` 予備5本。`3V3_D` はRP2040内蔵LDO単一供給。

* **`MCP23017`（`0x20`・Rev.D エラッタ対応）**: 入力9本＝`GPA0〜6`（SW1〜7）, `GPB0`（SW8）, `GPB1`（REC）。出力5本＝`GPA7`（PAD1）, `GPB2〜3`（PAD2〜3）, `GPB4`（RELAY）, `GPB5`（XSMT）。`GPA7`/`GPB7` は入力に使用しない。

* **Raspberry Pi 40ピン**: Pin 2/4 `5V_D`, Pin 6/9 `GND_D`, Pin 8/10 UART, Pin 11/13（`GPIO17/27`）ワイヤレス3段スライドSW（BLE/Wi-Fi、コモンGND）、USBポート↔RP2040-Zero（UAC1専用）。

### 5.4 筐体・メカ・操作系仕様

* **外形・構造**: 250 × 165 × 70 mm。3Dプリント筐体ベース ＋ 2.0 mm A5052アルミ裏打ち ＋ 3.0 mm ウォルナット天板（耐踏力確保）、着脱式保護カバー対応。

* **内部レイアウト**: 左側 Board 1（アナログ）、右手前底面 Board 2（デジタル）、右奥底面 汎用モバイルバッテリー室（105×70×20 mm・L字仕切り＋防振スポンジ＋ベルクロ）、その直上に着脱式2mmアルミ中棚（1mm断熱シート＋奥ツメ2＋手前ローレットネジ2）でPiを搭載。

* **放熱・操作系**: 左右両側面（吸気/排気）＋背面排気（すべて保護カバースカート下 `Y < 59 mm` に配置）。背面10端子（I/O＋USB-C）、左奥＝無線3段SW、右奥＝電源丸SW、天板右奥＝REC、天板＝8SW＋2.0" IPS＋37個WS2812B（外周24＋SW8＋PAD4＋L/R1）。

## 6. 推奨 GitHub リポジトリ構成

ドキュメント・回路・ファーム・Piソフトを1つのモノレポで一元管理する構成を推奨する。

```
migry/
├── README.md                     # プロジェクト概要・クイックスタート・現在のステータス
├── docs/
│   ├── REQUIREMENTS.md           # 本ドキュメント（全体要件・アーキテクチャ正本）
│   ├── WIRING_NETLIST.md         # Step 2 確定・完全配線表（Board 1 / Board 2 / ハーネス）
│   ├── PROTOCOL.md               # Pi⇔RP2040 COBSプロトコル・WebSocket/REST API仕様
│   └── ROADMAP.md                # Step 1〜6 および Phase 2〜3 進捗管理
├── hardware/
│   ├── kicad/                    # Board 1 / Board 2 回路図・PCB・BOM・Gerber
│   ├── enclosure/                # 3Dプリント筐体・保護カバー・中棚 CAD/STL
│   └── visualizer/               # 3Dビジュアライザ（migry_v6_3d.html）
├── firmware/
│   ├── step1_uac1_test/          # Step 1 RP2040 UAC1 3in/2out 耐久検証ファーム
│   └── rp2040_main/              # Step 4 RP2040 本番ファーム
├── pi_os/
│   ├── step1_soak_test/          # Step 1 Pi ALSA 30分 XRUN=0 耐久テストスイート
│   └── setup/                    # Step 3 overlayroot・/data分離・rfkill・systemd構築スクリプト
└── software/
    ├── migry_dsp/                # Step 5 C++/Rust リアルタイムDSPエンジン
    ├── migry_ctrl/               # Step 5 State Manager・UART・Webサーバ
    └── web_ui/                   # Step 5 ローカルPWA（PLAY / EDIT / FILES）

```

## 7. 開発ロードマップとゲート基準（Step 1〜Step 6）

| Step | 担当領域 | 完了条件（ゲート基準） | 現在状態 | 
| ----- | ----- | ----- | ----- | 
| **Step 1** | 音声USB-UAC1検証 | RP2040＋Pi実機で30分間 `XRUN=0`、クリック音なし、往復10ms以下 | キット作成済み（実機テスト待ち） | 
| **Step 2** | 回路・配線設計 | Board 1/2 完全配線表および電気監査PASS | 完了 | 
| **Step 3** | Pi OS基盤 | `overlayroot`＋`/data`分離＋3段SW連動`rfkill`＋2プロセス自動起動が動作 | 構築スクリプト作成済み（実機投入待ち） | 
| **Step 4** | RP2040 本番ファーム | I2S Slave＋UAC1＋COBS UART＋MCP23017＋SPI1 IPS＋37 LED統合動作 | 未着手 | 
| **Step 5** | Pi 本体アプリ | `migry-ctrl`＋Web UI＋`migry-dsp`（固定3ch＋NAM/IR/FX）結合動作 | 未着手 | 
| **Step 6** | 基板製造・筐体組立 | KiCad→JLCPCB発注、筐体組立、全端子・全SW実音テスト合格（**MVP完成**） | 未着手 | 
