# migry v6.0 KiCad 8 PCB 設計・JLCPCB 製造ガイド

**対象基板**: Board 1（アナログ・電源・ADC/DAC・リレー）および Board 2（デジタル・RP2040-Zero・MCP23017・Pi 4B インターフェース）  
**基準仕様**: `docs/REQUIREMENTS.md` / `docs/WIRING_NETLIST.md` / `docs/BOM_AND_PROCUREMENT.md`  
**製造想定**: JLCPCB（Board 1: 4 層推奨 / 2 層互換、Board 2: 2 層、FR-4 1.6 mm、銅箔 1 oz、鉛フリー HASL または ENIG）

## ディレクトリ構成

- `board1_analog/board1_netlist.json` — Board 1 機械可読ネットリスト（部品・フットプリント・ピン・ネット・設計ルール）
- `board1_analog/bom_jlcpcb.csv` — Board 1 JLCPCB 互換 BOM
- `board2_digital/board2_netlist.json` — Board 2 機械可読ネットリスト
- `board2_digital/bom_jlcpcb.csv` — Board 2 JLCPCB 互換 BOM
- `verify_pcb_netlist.py` — Python 3 標準ライブラリ ERC・BOM 整合検証スクリプト

---

## 1. 基板スタックアップ・共通デザインルール（KiCad 8 ボードセットアップ）

### 1.1 Board 1：4 層スタックアップ（推奨・AGND/PGND ケルビン分離）

Board 1 は 3A 級スイッチング電源・リレーと 24-bit 高インピーダンス入力が同居するため、**JLCPCB 4 層（100×100 mm 以内、JLC04161H-7628）** を推奨する（2 層で製造する場合は B.Cu にゾーン分割を適用）。

| レイヤー | 役割 | 配線・プレーン方針 |
| :--- | :--- | :--- |
| **L1 (`F.Cu`)** | 主信号・部品実装面 | アナログ小信号、12.288 MHz、I2S、電源入力部品。デジタル配線は `AGND` 領域の上を跨がない |
| **L2 (`In1.Cu`)** | 基準 GND プレーン（3 分割） | **`AGND`（左）**・**`DGND`（中央〜右上）**・**`PGND`（右・電源ゾーン）** を物理的に分離し、`NT1`（`PGND → DGND`）と `NT2`（`DGND ⇔ AGND`、ADC/DAC 直下）の 1 点スター点のみで接続 |
| **L3 (`In2.Cu`)** | 電源プレーン（島分割） | `9V_A`・`5V_A`・`3V3_A`（左側アナログ島）と `V_BUS_9V`・`5V_D`（右側パワー島）を明確に分離 |
| **L4 (`B.Cu`)** | 補助信号・大電流リターン | `PGND` 親ハブ（`C_5VD_BULK` マイナス端子）周りの太い大電流リターンおよび低速制御線 |

Board 2 は 2 層（`F.Cu`: デジタル信号＋`5V_D`/`3V3_D`、`B.Cu`: ベタ `DGND`＋`J_PWR → H_LED / J_PI_GPIO` 用 `PGND` コリドー、`NT201` 1 点結合）で構成する。

### 1.2 KiCad 8 DRC 共通デザインルール（JLCPCB マージン設定）

| パラメータ | 設定値（推奨） | JLCPCB 最小仕様 | 備考 |
| :--- | :--- | :--- | :--- |
| 基板外形サイズ | **Board 1: 98×95 mm / Board 2: 95×85 mm** | 100×100 mm 割引枠 | 筐体内部（左: Board 1 / 右手前: Board 2）に余裕配置 |
| 最小配線幅（信号線） | **0.25 mm**（10 mil） | 0.127 mm (2層) / 0.09 mm (4層) | I2S・I2C・SPI・アナログ小信号 |
| 大電流電源幅（`V_BUS_9V`, `5V_D`, `PGND`） | **2.0 mm 以上**（または銅箔ゾーン） | — | 最大 3A 箇所は並列ビア（0.80/0.40 mm）で強化 |
| アナログ電源幅（`9V_A`, `5V_A`, `3V3_A`） | **0.8 mm 〜 1.0 mm** | — | 低インピーダンス化 |
| 最小クリアランス（導体間隔） | **0.20 mm**（8 mil） | 0.127 mm | 高歩留まり・手はんだ修正容易性確保 |
| ビア径 / ドリル径 | **0.60 mm / 0.30 mm**（電源 0.80 / 0.40 mm） | 0.45 / 0.30 mm | 信号リターン・GND ステッチング用 |
| 基板端〜銅箔クリアランス | **0.50 mm** | 0.30 mm | 外形ルータ加工時の剥離防止 |
| シルク文字高 / 線幅 | **1.0 mm / 0.15 mm** | 0.8 / 0.15 mm | ピン 1・極性（`+`/`-`）・電圧・注意事項を明記 |
| 取付穴（マウンティングホール） | **M3 NPTH × 4 隅（ドリル 3.2 mm / 絶縁 6.0 mm）** | — | GND ループ防止のため非接続（絶縁ランド） |

---

## 2. 回路図 → PCB レイアウト設計ルール

### 2.1 Board 1 物理ゾーニング＆ケルビン分岐スター GND

1. **電源・大電流ゾーン（右側・`J_PWR` 付近）**:
   - `J_USB_PD`, `M_PD1 (CH224K)`, `J_DC_IN`, `D1/D2 (SB540)`, `F1 (3A PTC)`, `J_SW_PWR`, `D3 (SMBJ12A)`, `M_DCDC1 (5V/3A Buck)`, `C_5VD_BULK (1000µF)`, `J_PWR`, `K1 (941H-2C-5D)`, `Q1 (2SC1815)` を集約。
   - `C_5VD_BULK` マイナス端子を **`PGND` 親ハブ** とし、`J_PWR (Pin 3,4)`・`Q1 (E)`・入力 GND・`D3 (A)` を直結する。この大電流領域をオーディオエリアに侵入させない。
2. **デジタル・ADC/DAC 境界ゾーン（中央〜右上・`J_SIG` 付近）**:
   - `OSC1 (12.288 MHz)`, `U1/U2 (PCM1808)`, `U3 (PCM5102A)`, `R_ISO1〜5 (150Ω)`（または `SN74AXC4T774`）, `J_SIG` を配置。
   - `PCM1808`・`PCM5102A` はアナログピン側を左（`AGND`）、デジタルピン側を右（`DGND`）に向け、直下に **`NT2`（`DGND ⇔ AGND` 1 点スター点）** を置く。`PGND` 親ハブから `NT1` 経由で幅 2.0 mm の独立ケルビン枝を 1 本だけ引く。
3. **ピュア・アナログゾーン（左側・入出力コネクタ側）**:
   - `FB1`, `U_REG5A (TA4805S)`, `U_REG33A (NJM2845DL1-33)`, `U4/U5 (MCP6022-I/P)`, `U6 (NJM2732D)`, `U7 (NJM4556AD)`, `U8〜U10 (CPC1017N)`, 入力/出力 JST-XH を配置。

### 2.2 `12.288 MHz` クロック＆ I2S 配線ルール

- **`12.288 MHz` (`OSC1`)**: `U1`/`U2` の `SCKI (Pin 6)` から **15 mm 以内** に配置し、`OSC1 OUT` 直近に `R_MCLK1/R_MCLK2 (33Ω)` を置いてスター分岐する。**12.288 MHz は絶対に `J_SIG` へ出さない**。下層（L2）は切れ目のない `DGND` プレーンとし、周囲を `DGND` ガードビアで囲む。
- **I2S 5 線 (`BCK`, `LRCK`, `DIN1`, `DIN2`, `DOUT`)**:
  - Board 1 側 `J_SIG` 入口直近（10 mm 以内）に **`R_ISO1〜5 (150Ω)`**（または Ioff 対応 `SN74AXC4T774`）を配置し、電源投入順ズレによるバックパワーを防止する。
  - `J_SIG` は奇数ピン＝I2S 信号、偶数ピン（Pin 2, 4, 6, 8, 10, 16）＝`DGND` とし、フラットケーブル長は 150 mm 以内に収める。
  - `I2S_BCK`（3.072 MHz）と `I2S_LRCK`（48 kHz）は平行長を短く保ち、高インピーダンスな `CH1〜3` 入力（`1MΩ` ノード）から **15 mm 以上** 離す。

### 2.3 クリティカル部品チェックポイント（4 大電気監査項目）

1. **`PCM1808` マスター／スレーブ設定**:
   - `U1 (#1)`: `MD0=3V3_A(H)`, `MD1=3V3_A(H)`, `FMT=DGND(L)`（**256fs Master**）
   - `U2 (#2)`: `MD0=DGND(L)`, `MD1=DGND(L)`, `FMT=DGND(L)`, `VINR=VREF_2V5`（**Slave・未使用入力終端**）
2. **`PCM5102A` (`U3`) `XSMT` ＆ `SCK`**:
   - `SCK (Pin 12)` は `DGND` 固定（内部 PLL 有効）。
   - `XSMT (Pin 17)` は `R_XSMT_SER (2.2kΩ)` ＋ `R_XSMT_PD (10kΩ)` のみ実装し、**`1 µF` コンデンサは絶対に置かない**。
3. **LDO ピン配列・オペアンプ耐圧**:
   - `TA4805S`: **Pin 1: IN / Pin 2: OUT / Pin 3: GND**（7805 と 2-3 逆転）。出力直近 5 mm 以内に **`C_5VA_OUT1 (33µF 電解)` 必須**。
   - `NJM2845DL1-33`: **Pin 1: VIN / Pin 2: GND / Pin 3: VOUT**。
   - `MCP6022-I/P` (`U4`, `U5`): 電源は **`5V_A` 専用（最大定格 5.5V 厳守）**。シルクに `5V_A ONLY` と明記。
4. **Board 2 (`RP2040-Zero` / `MCP23017`)**:
   - `RP2040-Zero` (`U201`): 側面エッジピンのみ使用。裏面 SMD パッド（`GP16〜25`）直下は配線・ビア禁止（レジスト絶縁）。`3V3_D` は `U201` 内蔵 LDO 単一供給とする。
   - `MCP23017` (`U202`, `0x20`): Rev.D エラッタ対策のため **`GPA7` は出力（`CTRL_PAD1`）、`GPB7` は未使用出力** 固定（入力使用禁止）。
   - `74AHCT1G125` (`U203`)＋`R206 (330Ω)`＋`C212 (100µF)` は `H_LED` 直近に配置。

---

## 3. 自動 ERC・BOM 整合検証スクリプト実行

ネットリストまたは BOM を編集したら、必ず以下のスクリプトを実行して **100% PASS** を確認する。

```bash
python3 hardware/kicad/verify_pcb_netlist.py
```

検証内容：
- `J_PWR` (4P) および `J_SIG` (16P、Pin 2,4,6,8,10,16 の `DGND` 含む) の Board 1 ⇔ Board 2 1:1 ピン整合
- 意図しない単ピン浮遊ネット 0 件、全ネット宣言整合
- 4 大電気監査不変条件（`PCM1808 #1` Master、`XSMT` コンデンサ禁止、`J_SIG` バックパワー防止、`MCP23017` Rev.D `GPA7`/`GPB7` 出力固定）
- `3V3_D` 単一電源（RP2040 内蔵 LDO）およびアナログ／デジタル電源レール完全分離
- `TA4805S` / `NJM2845DL1-33` ピン配列、`MCP6022` 5V_A 厳守、`K1` リレー `5V_D/PGND` 分離
- 両基板 `bom_jlcpcb.csv` の構文・必須列・ネットリストとの 1:1 部品／フットプリント一致

---

## 4. JLCPCB Gerber / Drill 出力設定（KiCad 8）

1. **Gerber 出力（ファイル → プロット）**:
   - フォーマット: `Gerber`
   - 出力レイヤー:
     - Board 1 (4 層): `F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu`, `F.Paste`, `B.Paste`, `F.Silkscreen`, `B.Silkscreen`, `F.Mask`, `B.Mask`, `Edge.Cuts`
     - Board 2 (2 層): `F.Cu`, `B.Cu`, `F.Paste`, `B.Paste`, `F.Silkscreen`, `B.Silkscreen`, `F.Mask`, `B.Mask`, `Edge.Cuts`
   - オプション:
     - 「Protel ファイル拡張子を使用」: **ON**（推奨）
     - 「フットプリントの値をプロット」: OFF、「リファレンスをプロット」: ON
     - 「マスク上のシルクを除外」: **ON**
     - 「X2 拡張フォーマットを使用」: ON、座標フォーマット: `4.6 (mm)`
2. **ドリルファイル出力（ドリルファイルを生成）**:
   - フォーマット: `Excellon`、単位: `ミリメートル`、ゼロフォーマット: `小数点形式`
   - **PTH と NPTH を別ファイルに分ける**（M3 絶縁取付穴を NPTH として確実に出力）
   - マップファイル: `Gerber`
3. **ZIP 化＆プレビュー**:
   - 生成された Gerber + `.drl` をボードごとに 1 つの ZIP にまとめ、**JLCPCB Gerber Viewer** で各層（特に `In1.Cu` の `AGND/DGND/PGND` 分割、`Edge.Cuts`、`NPTH` 穴、シルク被り）を目視確認する。

---

## 5. JLCPCB 発注前 最終チェックリスト

- [ ] `python3 hardware/kicad/verify_pcb_netlist.py` が **100% PASS** であること
- [ ] KiCad 8 回路図 ERC および PCB DRC が **エラー 0 件・未接続 0 件** であること（`NetTie` のみ意図通り許可）
- [ ] `TA4805S`（`1:IN, 2:OUT, 3:GND` + `33µF` 電解）および `NJM2845DL1-33`（`1:VIN, 2:GND, 3:VOUT`）のフットプリントとシルクが一致していること
- [ ] `MCP6022-I/P` (`U4`, `U5`) の Pin 8 が `5V_A` のみに接続され、`9V_A` に誤接続されていないこと
- [ ] `U1 (PCM1808 #1)` = `MD0=H, MD1=H, FMT=L`、`U2 (PCM1808 #2)` = `MD0=L, MD1=L, FMT=L, VINR=VREF_2V5`、`U3 (PCM5102A)` = `SCK=DGND` かつ `XSMT` にコンデンサ無しであること
- [ ] `PGND`（`J_PWR` / DC-DC / リレー）が `AGND` 領域を横切らず、`NT1`・`NT2` の 1 点スター点経由でのみ結合していること
- [ ] `J_PWR`（4P JST-XH）と `J_SIG`（2×8 ボックスヘッダ）の 1 番ピン位置・キー溝向きが Board 1 と Board 2 で鏡像ミスなく一致していること
- [ ] 基板外形 ≤ 100×100 mm、M3 NPTH 取付穴座標が `hardware/enclosure/` CAD と一致し、電解コンデンサ・DC-DC モジュールの高さが中棚・天板と干渉しないこと
- [ ] JLCPCB Gerber Viewer で 3D ビューおよび各層銅箔を最終確認済みであること
