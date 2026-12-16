# migry v6.0

オープンなニューラルアンプモデル（`.nam`）、3 チャンネル同時独立オーディオ入力、8 フットスイッチ、2.0" IPS 液晶、37 球 WS2812B LED、および市販モバイルバッテリーによる無停電駆動を 1 台に統合した DIY マルチエフェクター／アンプシミュレーターです。

ハードウェアは拡張余地を持ったフルスペックの「器」として確定し、ソフトウェアは確実に完成させるための引き算設計（**Phase 1 MVP → Phase 2 → Phase 3** の段階リリース）を採用しています。

- **目標部品コスト**: 約 23,400〜28,300 円（手持ちモバイルバッテリーおよび無料 3D プリンタ利用前提）
- **現在ステータス**: Step 1〜6（Phase 1 MVP：設計・製造データ・ファーム・Pi ソフトウェア・自動統合テスト一式）完了・全監査 PASS

---

## 主要スペック一覧

| カテゴリ | 仕様 |
| :--- | :--- |
| **メイン CPU** | Raspberry Pi 4B（1GB / 2GB、64-bit Raspberry Pi OS Lite / USB xHCI） |
| **I/O コプロセッサ** | RP2040-Zero（側面 20 ピンのみ使用、PIO0 I2S Slave / PIO1 WS2812B / SPI1 IPS / I2C0 MCP23017 / UART0 COBS） |
| **音声インターフェース** | USB 1.1 Full-Speed UAC1 3in/2out（`48 kHz / 24-bit S24_3LE`、公称 723 B/ms、Explicit Feedback EP 付き） |
| **アナログ I/O** | 3ch 独立入力（1MΩ `MCP6022` + フォト MOS PAD -12.7dB ×3）、機械トゥルーバイパス（`941H-2C-5D`）、Line Out L/R（`PCM5102A`）、HP Out（`NJM4556AD` 9V 駆動） |
| **クロック同期** | Board 1 外付け `12.288 MHz` CMOS 発振器 → `PCM1808 #1`（256fs Master）で `PCM1808 #2`・`PCM5102A`・RP2040 を完全同期 |
| **リアルタイム性能** | 往復レイテンシ **10 ms 以下**（目標 6〜9 ms）、30 分連続稼働 **XRUN = 0**（`SCHED_FIFO` prio 80, `isolcpus=2,3`, ALSA 直結） |
| **ソフトウェア構成** | 2 プロセス分離（`migry-dsp` + `migry-ctrl`）＋ DB レス JSON、ローカル Web UI（PWA 3 タブ: PLAY / EDIT / FILES） |
| **電源・耐障害性** | USB-C PD 9V（`CH224K`）＋ DC 9V OR 入力＋内蔵モバイルバッテリー室（105×70×20 mm）、`overlayroot` RO 化＋`/data` Atomic Write |
| **筐体・操作系** | 250 × 165 × 70 mm（3D プリント＋2.0 mm A5052 アルミ裏打ち＋3.0 mm ウォルナット天板）、8 SW＋REC＋2.0" IPS＋37 球 WS2812B＋着脱式保護カバー |

---

## ディレクトリマップ

```text
migry/
├── README.md                     # 本ファイル（概要・クイックスタート）
├── HANDOFF.md                    # 別モデル／開発者向け引き継ぎ書・今後の TODO・既知の罠
├── .gitignore                    # KiCad / Pico SDK / C・C++ / Python / OS 一時ファイル除外設定
├── docs/
│   ├── PROJECT_OVERVIEW.md       # 何がしたいのか・具体的な機能・設計思想・現在地の全体まとめ
│   ├── REQUIREMENTS.md           # 全体要件定義・システムアーキテクチャ正本（v6.0-rev1）
│   ├── WIRING_NETLIST.md         # Step 2 確定・完全配線表（Board 1 / Board 2 / ハーネス）
│   ├── BOM_AND_PROCUREMENT.md    # 部品表（BOM）・購入先・価格比較
│   ├── ENCLOSURE_SPEC.md         # 筐体・メカ完全寸法仕様（3Dモデル実測準拠）
│   ├── PROTOCOL.md               # State JSON・WS/REST API・UART COBS・SHM/UDS IPC 仕様書
│   ├── ROADMAP.md                # Step 1〜6 および Phase 2〜3 ゲート基準・再現チェックリスト
│   └── INTEGRATION_TEST.md       # Step 6 総合統合・実機ブリングアップ手順書
├── hardware/
│   ├── kicad/                    # Board 1 / Board 2 ネットリスト・JLCPCB BOM・自動監査 (verify_pcb_netlist.py)
│   ├── enclosure/                # OpenSCAD (migry_v6_enclosure.scad)・加工 DXF (dxf/)・寸法検証
│   └── visualizer/               # 3D ビジュアライザ（migry_v6_3d.html）
├── scripts/
│   └── migry_bringup_check.py    # Step 6 全系自動ブリングアップ診断スクリプト
├── firmware/
│   ├── step1_uac1_test/          # Step 1 RP2040 UAC1 3in/2out 耐久検証ファーム
│   └── rp2040_main/              # Step 4 RP2040 本番ファームウェア（デュアルコア I2S+UAC1/UI）
├── pi_os/
│   ├── step1_soak_test/          # Step 1 Pi ALSA 30 分 XRUN=0 耐久テストスイート
│   └── setup/                    # Step 3 overlayroot・/data 分離・rfkill・systemd 構築
└── software/
    ├── migry_dsp/                # Step 5 C++17 リアルタイム DSP エンジン（ALSA/NAM/IR/SHM/UDS）
    ├── migry_ctrl/               # Step 5 State Manager・UART・Web サーバ（Python 3 標準ライブラリ）
    └── web_ui/                   # Step 5 ローカル PWA（PLAY / EDIT / FILES）
```

---

## ドキュメント一覧

- **[プロジェクト概要：何がしたいのか・何を作るのか (`docs/PROJECT_OVERVIEW.md`)](docs/PROJECT_OVERVIEW.md)**（目的・具体的な体験・設計思想・現在地のまとめ）
- **[引き継ぎ書・今後の TODO・既知の罠 (`HANDOFF.md`)](HANDOFF.md)**（別モデル・開発者の作業開始前に必読）
- [要件定義・システムアーキテクチャ仕様書 (`docs/REQUIREMENTS.md`)](docs/REQUIREMENTS.md)
- [完全通信・データ契約仕様書 (`docs/PROTOCOL.md`)](docs/PROTOCOL.md)
- [開発ロードマップ・ゲート基準・チェックリスト (`docs/ROADMAP.md`)](docs/ROADMAP.md)
- [Step 6 総合統合・実機ブリングアップ手順書 (`docs/INTEGRATION_TEST.md`)](docs/INTEGRATION_TEST.md)
- [Step 6 自動ブリングアップ診断スクリプト (`scripts/migry_bringup_check.py`)](scripts/migry_bringup_check.py)
- [完全配線表・ネットリスト (`docs/WIRING_NETLIST.md`)](docs/WIRING_NETLIST.md)
- [部品表（BOM）・調達ガイド (`docs/BOM_AND_PROCUREMENT.md`)](docs/BOM_AND_PROCUREMENT.md)
- [筐体・メカ完全寸法仕様書 (`docs/ENCLOSURE_SPEC.md`)](docs/ENCLOSURE_SPEC.md)
- [KiCad 8 PCB 設計・レイアウトガイド (`hardware/kicad/README.md`)](hardware/kicad/README.md) / [PCB ネットリスト自動検証 (`hardware/kicad/verify_pcb_netlist.py`)](hardware/kicad/verify_pcb_netlist.py)
- [筐体 3Dプリント＆組立・保守手順書 (`hardware/enclosure/README.md`)](hardware/enclosure/README.md) / [OpenSCAD モデル (`hardware/enclosure/migry_v6_enclosure.scad`)](hardware/enclosure/migry_v6_enclosure.scad) / [加工用 DXF 一式 (`hardware/enclosure/dxf/`)](hardware/enclosure/dxf/)
- [Step 1 Pi 耐久テスト手順書 (`pi_os/step1_soak_test/README.md`)](pi_os/step1_soak_test/README.md)
- [Step 3 Pi OS 基盤セットアップ手順書 (`pi_os/setup/README.md`)](pi_os/setup/README.md)
- [Step 4 RP2040-Zero 本番ファームウェア手順書 (`firmware/rp2040_main/README.md`)](firmware/rp2040_main/README.md)
- [Step 5 リアルタイム DSP エンジン手順書 (`software/migry_dsp/README.md`)](software/migry_dsp/README.md)
- [Step 5 コントロールデーモン手順書 (`software/migry_ctrl/README.md`)](software/migry_ctrl/README.md)
- [Step 5 ローカル Web UI (PWA) 手順書 (`software/web_ui/README.md`)](software/web_ui/README.md)
- [3D 外観・内部レイアウトビジュアライザ (`hardware/visualizer/migry_v6_3d.html`)](hardware/visualizer/migry_v6_3d.html)

---

## クイックスタート：Step 1（今すぐできる 30 分耐久検証）

基板製造の前に、手元の **RP2040-Zero** と **Raspberry Pi** を USB 接続して「3in/2out 48 kHz / 24-bit (`S24_3LE`) が 30 分間 `XRUN=0` で安定動作するか」を検証します。

### 1. RP2040-Zero ファームウェアのビルドと書き込み

Pico SDK が導入された環境（`PICO_SDK_PATH` 設定済み）で以下を実行します。

```bash
cd firmware/step1_uac1_test
cmake -B build -DPICO_BOARD=waveshare_rp2040_zero
cmake --build build -j
```

RP2040-Zero の `BOOT` ボタンを押しながら PC に接続し、生成された `build/migry_uac1_test.uf2` をマスストレージへコピーして書き込みます。

### 2. Raspberry Pi のリアルタイム事前設定

Raspberry Pi 上で必要パッケージを導入し、CPU 2/3 の分離とリアルタイム権限を設定します。

```bash
sudo apt-get update
sudo apt-get install -y build-essential libasound2-dev alsa-utils curl python3

# リアルタイム権限設定
sudo tee /etc/security/limits.d/audio.conf >/dev/null <<'EOF'
@audio   -  rtprio     95
@audio   -  memlock    unlimited
EOF
sudo usermod -aG audio "$USER"
```

さらに `/boot/firmware/cmdline.txt` の**既存 1 行の末尾**にスペース区切りで `isolcpus=2,3` を追記して再起動します。

### 3. 30 分 XRUN=0 耐久テストの実行

書き込み済みの RP2040-Zero を Raspberry Pi の USB ポートへ接続し、ALSA カード名を確認した上でテストを実行します。

```bash
cat /proc/asound/cards   # migry が表示されることを確認

cd pi_os/step1_soak_test
chmod +x run_soak_test.sh

# 本番条件（30分 / 64フレーム / 2ピリオド / CPU 2固定 / 擬似本番負荷あり）
./run_soak_test.sh --device hw:CARD=migry,DEV=0 --period 64 --periods 2 --duration 1800 --cpu 2
```

- **合格基準**: 終了コード `0`、`CAP_XRUN=0` かつ `PLAY_XRUN=0`（60 秒スモークテストは `--duration 60` を指定）。
- 詳細オプションや切り分け手順は [pi_os/step1_soak_test/README.md](pi_os/step1_soak_test/README.md) を参照してください。

---

## ライセンスおよび注意事項

- **ライセンス**: 本リポジトリのソフトウェア・ファームウェア・ドキュメント・ハードウェア設計データは、特記のない限りオープンな DIY 学習・再現用途として公開されています（商用利用や個別ライブラリ（TinyUSB, Pico SDK, NAM 等）のライセンス条件は各依存元の規定に従ってください）。
- **電気・安全上の注意事項**:
  - 本機は 9V 電源・リチウムイオン系モバイルバッテリーおよび大電流 5V 系統を扱います。通電前に必ず極性・短絡・`MCP6022`（最大定格 5.5V 厳守）および各レギュレータ出力電圧をテスターで確認してください。
  - 初回音出し時はヘッドホンやアンプの音量を最小にし、`master.output_level_db` の初期値（`-6.0 dB`）およびミュート動作を確認してから音量を上げてください。
  - 製作・改造・ライブ使用に伴う機器破損や事故についてはすべて自己責任にて実施してください。

- **設計ガイド**: [hardware/kicad/README.md](hardware/kicad/README.md)（KiCad 2層基板） / [hardware/enclosure/README.md](hardware/enclosure/README.md)（3Dプリント＆組立） / [pi_os/setup/README.md](pi_os/setup/README.md)（Step 3 Pi 4B OS基盤） / [firmware/rp2040_main/README.md](firmware/rp2040_main/README.md)（Step 4 RP2040 本番ファーム） / [software/migry_dsp/README.md](software/migry_dsp/README.md)（Step 5 DSP） / [software/migry_ctrl/README.md](software/migry_ctrl/README.md)（Step 5 制御） / [software/web_ui/README.md](software/web_ui/README.md)（Step 5 Web UI）
