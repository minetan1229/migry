# migry v6.0 通信・データ契約仕様書（PROTOCOL）

**版数**: v6.0-rev1（`docs/REQUIREMENTS.md` v6.0-rev1 準拠）  
**対象コンポーネント**: `migry-ctrl`（正本サーバ）、`migry-dsp`（リアルタイムDSP）、Web UI（PWA）、RP2040-Zero（I/Oコプロセッサ）

本仕様書は、`migry v6.0` を構成する全サブシステム間のデータ構造・API・バイナリフレーム・プロセス間通信（IPC）の厳密な契約を定義する。すべての状態変更は **`migry-ctrl` を唯一の正本（Single Source of Truth）** として一元管理し、`revision` 番号を付して各サブシステムへ一方向配信する。

```text
[Web UI (PWA)] ── WS /ws & REST ──▶ [migry-ctrl (SSOT)] ── SHM / UDS ──▶ [migry-dsp (SCHED_FIFO)]
[RP2040-Zero]  ── UART0 COBS    ──▶  (revision採番・永続化) ◀── Meter ──── (ALSA 3in/2out)
```

---

## 1. State JSON 正本スキーマとストレージ永続化

### 1.1 State JSON 完全例（`/data/presets/001.json`）

```json
{
  "schema_version": 1,
  "revision": 42,
  "patch_id": 1,
  "name": "Clean Twin + Amb",
  "bypass": false,
  "ch1": {
    "pad": false,
    "mute": false,
    "input_gain_db": 0.0,
    "nam": {
      "enabled": true,
      "file": "fender_twin_clean.nam",
      "input_trim_db": 0.0,
      "output_level_db": 0.0
    },
    "ir": {
      "enabled": true,
      "file": "2x12_jensen_c12n_48k.wav",
      "level_db": 0.0,
      "low_cut_hz": 80.0,
      "high_cut_hz": 8500.0
    },
    "fx": [
      {
        "slot": 0,
        "type": "comp",
        "enabled": true,
        "params": {
          "threshold_db": -18.0,
          "ratio": 4.0,
          "attack_ms": 10.0,
          "release_ms": 80.0,
          "makeup_db": 3.0
        }
      },
      {
        "slot": 1,
        "type": "drive",
        "enabled": false,
        "params": {
          "drive": 0.45,
          "tone": 0.55,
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
        "enabled": true,
        "params": {
          "delay_ms": 380.0,
          "feedback": 0.30,
          "delay_mix": 0.22,
          "reverb_decay": 0.45,
          "reverb_mix": 0.25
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
    "send_fx_db": -12.0,
    "level_db": -3.0,
    "pan": -0.2
  },
  "ch3": {
    "pad": false,
    "mute": true,
    "input_gain_db": 0.0,
    "eq": {
      "low_db": 0.0,
      "mid_db": 0.0,
      "mid_freq_hz": 1000.0,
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
```

### 1.2 フィールド型・範囲・デフォルト値一覧

| パス | 型 | 範囲 / 制約 | デフォルト値 | 備考 |
| :--- | :--- | :--- | :--- | :--- |
| `schema_version` | `uint32` | `1`（固定） | `1` | 後方互換判定用 |
| `revision` | `uint32` | `0 .. 4294967295` | `0` | 変更ごとに `migry-ctrl` が `+1`（単調増加） |
| `patch_id` | `uint8` | `1 .. 128` | `1` | `/data/presets/001.json` 〜 `128.json` に対応 |
| `name` | `string` | ASCII/UTF-8、最大 16 バイト | `"Init Patch"` | RP2040 `STATE_SYNC` 送信時は 16 B で切り詰め |
| `bypass` | `bool` | `true` / `false` | `false` | `true` で Board 1 トゥルーバイパスリレー OFF（原音直結） |
| `ch1.pad` | `bool` | `true` / `false` | `false` | フォトMOS PAD1（`-12.7 dB`） |
| `ch1.mute` | `bool` | `true` / `false` | `false` | CH1 ミュート |
| `ch1.input_gain_db` | `float` | `-24.0 .. +24.0` | `0.0` | 入力トリム（dB） |
| `ch1.nam.enabled` | `bool` | `true` / `false` | `false` | NAM エンジン有効/無効 |
| `ch1.nam.file` | `string` | `/data/nam/` 内のファイル名（`""`可） | `""` | パストラバーサル（`..`, `/`）禁止 |
| `ch1.nam.input_trim_db` | `float` | `-18.0 .. +18.0` | `0.0` | NAM 入力ドライブ補正 |
| `ch1.nam.output_level_db` | `float` | `-24.0 .. +24.0` | `0.0` | NAM 出力メイクアップ |
| `ch1.ir.enabled` | `bool` | `true` / `false` | `false` | IR キャビネット畳み込み有効/無効 |
| `ch1.ir.file` | `string` | `/data/ir/` 内のファイル名（`""`可） | `""` | 48 kHz モノラル WAV |
| `ch1.ir.level_db` | `float` | `-24.0 .. +12.0` | `0.0` | IR 出力レベル |
| `ch1.ir.low_cut_hz` | `float` | `20.0 .. 500.0` | `80.0` | ハイパスフィルタ（Hz） |
| `ch1.ir.high_cut_hz` | `float` | `2000.0 .. 20000.0` | `8500.0` | ローパスフィルタ（Hz） |
| `ch1.fx[0..3].slot` | `uint8` | `0 .. 3` | `0..3` | 固定4段（0:comp, 1:drive, 2:mod, 3:delay_reverb） |
| `ch1.fx[0..3].type` | `string` | `"comp"`, `"drive"`, `"mod"`, `"delay_reverb"` | 各スロット固定 | Phase 1 は固定トポロジー |
| `ch1.fx[0..3].enabled` | `bool` | `true` / `false` | `false` | スロット ON/OFF |
| `ch1.fx[0..3].params.*` | `float` | 各FXパラメータ規定範囲（0.0〜1.0 / dB / ms / Hz） | 上記JSON参照 | SHM `ParamBlock.params[]` へマッピング |
| `ch1.level_db` | `float` | `-60.0 .. +12.0` | `0.0` | CH1 チャンネルフェーダー |
| `ch1.pan` | `float` | `-1.0 .. +1.0` | `0.0` | `-1.0`=L, `0.0`=C, `+1.0`=R |
| `ch2..3.pad` | `bool` | `true` / `false` | `false` | フォトMOS PAD2/PAD3（`-12.7 dB`） |
| `ch2..3.mute` | `bool` | `true` / `false` | `false` | CH2/CH3 ミュート |
| `ch2..3.input_gain_db` | `float` | `-24.0 .. +24.0` | `0.0` | 入力トリム（dB） |
| `ch2..3.eq.low_db` | `float` | `-12.0 .. +12.0` | `0.0` | 100 Hz ローシェルビング |
| `ch2..3.eq.mid_db` | `float` | `-12.0 .. +12.0` | `0.0` | パラメトリックピーク（Q=1.0） |
| `ch2..3.eq.mid_freq_hz` | `float` | `200.0 .. 4000.0` | `800.0` | ミッド中心周波数（Hz） |
| `ch2..3.eq.high_db` | `float` | `-12.0 .. +12.0` | `0.0` | 6 kHz ハイシェルビング |
| `ch2..3.send_fx_db` | `float` | `-60.0 .. 0.0` | `-60.0` | CH1 FX4（空間系）センド量（`-60.0`＝完全オフ） |
| `ch2..3.level_db` | `float` | `-60.0 .. +12.0` | `0.0` | CH2/CH3 フェーダー |
| `ch2..3.pan` | `float` | `-1.0 .. +1.0` | `0.0` | パン定位 |
| `master.output_level_db` | `float` | `-60.0 .. +6.0` | `-6.0` | PCM5102A 初期ゲイン `-6 dB` 補正準拠 |
| `master.limiter_enabled` | `bool` | `true` / `false` | `true` | マスタークリップ保護リミッター |
| `master.limiter_ceiling_db` | `float` | `-6.0 .. 0.0` | `-1.0` | リミッター上限（dBFS） |
| `master.hp_level_db` | `float` | `-60.0 .. 0.0` | `-6.0` | ヘッドホン出力目安ゲイン（ソフト側） |
| `footswitches[0..7]` | `array[8]` | 要素数 8 固定 | 上記JSON参照 | `index`(0..7), `label`(最大8B), `target`, `mode`(`"toggle"`/`"momentary"`), `color`(`#RRGGBB`) |

### 1.3 `/data/` ディレクトリ構造と Atomic Write 手順

OS パーティションは `overlayroot` により Read-Only 化され、永続データのみ独立パーティション `/data/`（ext4, `noatime,data=ordered`）に格納する。

```text
/data/
├── system.json             # 起動時パッチID、Wi-Fi AP設定、LED輝度上限(30〜50%)、チューナー基準(440Hz)
├── system.json.bak         # system.json 直前世代バックアップ
├── presets/
│   ├── 001.json            # パッチ #1 正本
│   ├── 001.json.bak        # パッチ #1 直前世代バックアップ
│   └── ... (最大 128.json)
├── nam/                    # ユーザーアップロード .nam モデル
├── ir/                     # 48 kHz / 24-bit モノラル変換済み IR .wav
└── recordings/             # Phase 2: マスター録音 WAV（生PCM追記＋ヘッダ修復対象）
```

#### Atomic Write 手順（電源ブチ切り耐性）

`migry-ctrl` が `001.json` 等の JSON を保存する際は、**直接上書きを厳禁**とし、以下の順序で原子的に更新する。

1. **JSON シリアライズ & バリデーション**: メモリ上で整形済み JSON バイト列を生成し、スキーマ検証する。
2. **バックアップ確保**: 既存の `/data/presets/001.json` が存在し有効な JSON であれば、`/data/presets/001.json.bak.tmp` へコピー → `fsync()` → `rename()` で `/data/presets/001.json.bak` を更新する。
3. **一時ファイル書き込み**: 同一ファイルシステム上に `/data/presets/001.json.tmp` を新規作成（`O_WRONLY | O_CREAT | O_TRUNC`）し、全バイトを書き込む。
4. **データ永続化**: 一時ファイルのファイルディスクリプタに対して `fsync(fd)` を実行し、`close(fd)` する。
5. **原子的置換**: `rename("/data/presets/001.json.tmp", "/data/presets/001.json")` を実行する。
6. **ディレクトリメタデータ永続化**: 親ディレクトリ `/data/presets/` を開いて `fsync(dir_fd)` を実行する。

#### 起動時・読み込み時の `.bak` 自動復旧手順

1. `001.json` を読み込み JSON パースおよび `schema_version` 検証を行う。
2. 破損または欠損を検出した場合、自動的に `001.json.bak` を読み込み、正常であれば `001.json` へ上記 Atomic Write 手順で復元する。
3. `.bak` も破損・欠損している場合は内蔵デフォルトパッチ（`Init Patch`, `bypass: false`, `master.output_level_db: -6.0`）を生成して起動を継続し、システム警告ログを記録する。

---

## 2. Web UI ⇔ `migry-ctrl` API 契約

ローカル Web サーバ（標準ポート `http://migry.local:80` / `http://192.168.4.1:80`）が静的 PWA アセット・REST API・WebSocket を単一プロセスで提供する。

### 2.1 WebSocket エンドポイント（`WS /ws`）

接続確立直後、`migry-ctrl` は必ず最新の `state_snapshot` を 1 回送信する。以降のリアルタイムメーターは **20 Hz（50 ms 周期）** で全接続クライアントへ配信する。

#### (A) Client → Server メッセージ

##### 1. `set_param`（連続・離散パラメータ変更）
```json
{
  "type": "set_param",
  "req_id": "ui-1042",
  "path": "ch1.fx[1].params.drive",
  "value": 0.62
}
```
- `path`: State JSON 内のドット/ブラケット記法パス。
- `value`: `number` / `boolean` / `string`（範囲外はクランプまたは `error` 返却）。

##### 2. `select_patch`（パッチ切替）
```json
{
  "type": "select_patch",
  "req_id": "ui-1043",
  "patch_id": 3
}
```
- `migry-ctrl` は `/data/presets/003.json` を読み込み、SHM パラメータ更新・UDS 経由の NAM/IR 非同期ロード・RP2040 `STATE_SYNC` 送信を行った上で、`state_snapshot` を配信する。

##### 3. `toggle_sw`（フットスイッチ論理操作）
```json
{
  "type": "toggle_sw",
  "req_id": "ui-1044",
  "index": 1
}
```
- `index`: `0 .. 7`（物理 SW1〜SW8 に対応）。`footswitches[index]` の割当（`target` / `mode`）を評価し、物理スイッチ押下と同一ロジックで状態遷移させる。

#### (B) Server → Client メッセージ

##### 4. `state_snapshot`（確定状態配信：接続時および `revision` 更新時）
```json
{
  "type": "state_snapshot",
  "req_id": "ui-1042",
  "state": {
    "schema_version": 1,
    "revision": 43,
    "patch_id": 1,
    "name": "Clean Twin + Amb",
    "bypass": false
  },
  "system": {
    "tuner_active": false,
    "recording": false,
    "ips_page": 0,
    "wireless_mode": "wifi"
  }
}
```
- `state` フィールドには 1.1 節の State JSON 全文を格納する。
- `req_id` は契機となったクライアント要求の ID（物理 SW 契機や初回接続時は `null`）。

##### 5. `meter`（リアルタイムメーター配信：20 Hz 固定）
```json
{
  "type": "meter",
  "ts_ms": 1734001234567,
  "in_db": [-24.5, -60.0, -96.0],
  "out_db": [-12.3, -12.1],
  "clip_mask": 0,
  "tuner": {
    "valid": true,
    "note": 69,
    "cents": -2,
    "freq_hz": 439.5
  },
  "sys": {
    "cpu_pct": 34,
    "temp_c": 48.2,
    "xrun": 0
  }
}
```
- `in_db`: `[CH1, CH2, CH3]` ピーク値（`-96.0 .. 0.0 dBFS`）。
- `out_db`: `[OUT_L, OUT_R]` ピーク値（`-96.0 .. 0.0 dBFS`）。
- `clip_mask`: bit0=IN1, bit1=IN2, bit2=IN3, bit3=OUT_L, bit4=OUT_R。

##### 6. `error`（要求拒否・エラー通知）
```json
{
  "type": "error",
  "req_id": "ui-1042",
  "code": "INVALID_PARAM",
  "message": "path 'ch1.unknown' is not writable"
}
```

---

### 2.2 REST API 契約

| メソッド | パス | 概要 | レスポンス |
| :--- | :--- | :--- | :--- |
| `GET` | `/api/presets` | 全プリセット一覧と現在のアクティブIDを取得 | `200 OK` JSON |
| `POST` | `/api/presets/:id/save` | 現在の実行状態（または任意State JSON）を指定スロット `:id`（`1..128`）へ Atomic 保存 | `200 OK` JSON |
| `POST` | `/api/files/nam` | `.nam` ファイルをアップロード（`multipart/form-data`, field=`file`） | `201 Created` JSON |
| `POST` | `/api/files/ir` | IR `.wav` ファイルをアップロード・48 kHz/24-bit モノラル自動リサンプリング | `201 Created` JSON |

#### 1. `GET /api/presets`
```json
{
  "active_patch_id": 1,
  "presets": [
    { "patch_id": 1, "name": "Clean Twin + Amb", "updated_at": "2026-12-12T07:00:00Z" },
    { "patch_id": 2, "name": "JCM800 Crunch",    "updated_at": "2026-12-12T07:05:12Z" }
  ]
}
```

#### 2. `POST /api/presets/:id/save`
- `:id`: `1 .. 128`（整数。範囲外は `400 Bad Request`）。
- リクエストボディ（任意）: `{ "name": "New Patch Name" }`（省略時は現在のメモリ上 State をそのまま保存、`name` 指定時は名称更新後に保存）。
- 処理: 1.3 節の Atomic Write 手順で `/data/presets/<id:03d>.json` を永続化し、`state_snapshot` を全 WS クライアントおよび RP2040 へブロードキャストする。
- レスポンス (`200 OK`):
```json
{
  "status": "saved",
  "patch_id": 2,
  "revision": 44,
  "name": "New Patch Name"
}
```

#### 3. `POST /api/files/nam`
- `Content-Type: multipart/form-data`、フィールド名 `file`。
- バリデーション:
  - 拡張子 `.nam` のみ許可、最大ファイルサイズ **4 MB**。
  - ファイル名は英数字・`_`・`-`・`.` にサニタイズし、パス区切り文字を除去。
  - JSON パースにより NAM ヘッダ構造（`version`, `architecture`, `weights` 等）を検証後、Atomic Write で `/data/nam/<filename>` へ保存。
- レスポンス (`201 Created`):
```json
{
  "status": "uploaded",
  "file": "fender_twin_clean.nam",
  "size_bytes": 184320
}
```

#### 4. `POST /api/files/ir`
- `Content-Type: multipart/form-data`、フィールド名 `file`。
- バリデーションおよび自動変換:
  - 拡張子 `.wav` のみ許可、最大アップロードサイズ **8 MB**。
  - 入力 WAV のサンプルレート（44.1 / 48 / 88.2 / 96 kHz 等）およびチャンネル数を検査し、**48 kHz / 24-bit モノラル** へ自動リサンプリング（最大長 200 ms = 9,600 samples でトリミング・フェードアウト処理）して `/data/ir/<filename>` へ Atomic Write で保存する。
- レスポンス (`201 Created`):
```json
{
  "status": "uploaded",
  "file": "2x12_jensen_c12n_48k.wav",
  "original_sample_rate": 44100,
  "sample_rate": 48000,
  "channels": 1,
  "samples": 2048
}
```

---

## 3. Pi ⇔ RP2040 バイナリプロトコル（UART0）

### 3.1 物理層・フレーミング・CRC8 仕様

| 項目 | 仕様 |
| :--- | :--- |
| 物理ポート | RP2040 `UART0` (`GP0`=TX, `GP1`=RX, 47Ω直列) ⇔ Raspberry Pi Pin 8/10 |
| 通信パラメータ | `460800 bps`, 8 data bits, No parity, 1 stop bit (8N1), フロー制御なし |
| エンディアン | **リトルエンディアン（Little-Endian）** |
| フレーミング | **COBS（Consistent Overhead Byte Stuffing）** ＋ 終端デリミタ **`0x00`** |
| 誤り検出 | **CRC8-SMBUS**（多項式 `0x07`, 初期値 `0x00`, RefIn=`false`, RefOut=`false`, XorOut=`0x00`） |

#### 生フレーム構造（COBS エンコード前）

```text
+------------+-----------------------------+------------+
| msg_id (1B)| payload (N bytes, 固定長)    | crc8 (1B)  |
+------------+-----------------------------+------------+
 <=========== CRC8 算出対象 (1 + N bytes) ===========>
```

- 送信側: `[msg_id | payload | crc8]` の計 `N + 2` バイトを COBS エンコードし、末尾に `0x00` を 1 バイト付与して送信する。
- 受信側: `0x00` を検出するまでバッファリングし（最大 64 B 超は破棄）、COBS デコード後に `msg_id` に応じた固定長一致と CRC8 一致を検証する。不一致フレームは破棄する。

### 3.2 メッセージ一覧と厳密なバイトオフセット表

| 方向 | `msg_id` | 名称 | Payload 長 | 周期・契機 |
| :--- | :--- | :--- | :--- | :--- |
| `RP2040 → Pi` | `0x01` | `INPUT_EVENT` | **3 B** | 変化時のみ |
| `RP2040 → Pi` | `0x02` | `ACK_HEALTH` | **4 B** | 1 Hz 固定 |
| `Pi → RP2040` | `0x10` | `STATE_SYNC` | **23 B** | 状態変化時（および再同期時） |
| `Pi → RP2040` | `0x11` | `METER_TICK` | **8 B** | 20 Hz 固定（50 ms 周期） |

#### 1. `0x01 INPUT_EVENT`（`RP2040 → Pi`、Payload = 3 B）

| Offset | Size | 型 | フィールド名 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `0` | 1 B | `uint8_t` | `seq` | RP2040 側イベント連番（`0..255` ラップアラウンド） |
| `1` | 1 B | `uint8_t` | `key_id` | `0..7`=SW1..SW8 (`GPA0..6`, `GPB0`), `8`=REC (`GPB1`) |
| `2` | 1 B | `uint8_t` | `event_type` | `0x01`=PRESS（デバウンス後押下）, `0x02`=RELEASE, `0x03`=LONG_PRESS（600 ms 以上） |

#### 2. `0x02 ACK_HEALTH`（`RP2040 → Pi`、Payload = 4 B）

| Offset | Size | 型 | フィールド名 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `0` | 1 B | `uint8_t` | `last_seq` | 最後に正常受信した `STATE_SYNC.seq` |
| `1` | 1 B | `uint8_t` | `hw_flags` | bit0: I2Sクロック同期OK, bit1: USB UAC1ストリーミング中, bit2: MCP23017 I2C正常, bit3: IPS初期化済, bit4: WS2812B稼働中, bit5..7: 予約(0) |
| `2` | 1 B | `uint8_t` | `uart_rx_err` | 起動以降の COBS/CRC エラー累積数（255 飽和） |
| `3` | 1 B | `uint8_t` | `fw_version` | ファームバージョン（上位4bit=Major, 下位4bit=Minor、例 `0x10` = v1.0） |

#### 3. `0x10 STATE_SYNC`（`Pi → RP2040`、Payload = **23 B**）

| Offset | Size | 型 | フィールド名 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `0` | 1 B | `uint8_t` | `seq` | 同期連番（`revision & 0xFF`） |
| `1` | 1 B | `uint8_t` | `patch_id` | 現在のパッチ番号（`1..128`） |
| `2` | 1 B | `uint8_t` | `sw_mask` | SW1〜SW8 LED 点灯ビットマスク（bit0=SW1 .. bit7=SW8） |
| `3` | 1 B | `uint8_t` | `pad_mask` | bit0=PAD1 (`GPA7`), bit1=PAD2 (`GPB2`), bit2=PAD3 (`GPB3`), bit3=REC録音中フラグ, bit4..7=予約(0) |
| `4` | 1 B | `uint8_t` | `relay` | bit0=RELAY (`GPB4`, `0`=機械バイパス / `1`=エフェクトON), bit1=XSMT (`GPB5`, `0`=ミュート / `1`=出力有効), bit2..7=予約(0) |
| `5` | 1 B | `uint8_t` | `ips_page` | IPS 表示ページ（`0`=PLAY, `1`=METER, `2`=TUNER, `3`=SYS） |
| `6` | 1 B | `uint8_t` | `led_mode` | 外周24球 LED モード（`0`=OFF, `1`=STATIC, `2`=VU_METER, `3`=TUNER, `4`=REC_PULSE_1HZ） |
| `7..22` | 16 B | `char[16]` | `name` | パッチ名（最大 16 バイト、余白は `0x00` ゼロパディング、NULL終端は保証しない） |

#### 4. `0x11 METER_TICK`（`Pi → RP2040`、Payload = **8 B**）

| Offset | Size | 型 | フィールド名 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `0` | 1 B | `uint8_t` | `in1_lvl` | CH1 ピークレベル（`0..255`、線形マップ `-96 dBFS → 0`, `0 dBFS → 255`） |
| `1` | 1 B | `uint8_t` | `in2_lvl` | CH2 ピークレベル（`0..255`） |
| `2` | 1 B | `uint8_t` | `in3_lvl` | CH3 ピークレベル（`0..255`） |
| `3` | 1 B | `uint8_t` | `out_l_lvl` | OUT L ピークレベル（`0..255`） |
| `4` | 1 B | `uint8_t` | `out_r_lvl` | OUT R ピークレベル（`0..255`） |
| `5` | 1 B | `uint8_t` | `tuner_note` | 検出 MIDI ノート番号（`0..127`、`0xFF`=無音/未検出） |
| `6` | 1 B | `int8_t` | `tuner_cents` | チューナー偏差（`-50 .. +50` cents） |
| `7` | 1 B | `uint8_t` | `cpu_pct` | Pi DSP CPU 使用率（`0..100` %、`255`=未計測） |

### 3.3 そのままインクルードできる C ヘッダ定義（`migry_uart_proto.h`）

```c
#ifndef MIGRY_UART_PROTO_H
#define MIGRY_UART_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIGRY_UART_BAUDRATE        460800u
#define MIGRY_FRAME_DELIMITER      0x00u
#define MIGRY_MAX_RAW_FRAME_SIZE   32u
#define MIGRY_MAX_COBS_FRAME_SIZE  36u

/* Message IDs */
typedef enum {
    MIGRY_MSG_INPUT_EVENT = 0x01u,  /* RP2040 -> Pi (3 B)  */
    MIGRY_MSG_ACK_HEALTH  = 0x02u,  /* RP2040 -> Pi (4 B)  */
    MIGRY_MSG_STATE_SYNC  = 0x10u,  /* Pi -> RP2040 (23 B) */
    MIGRY_MSG_METER_TICK  = 0x11u   /* Pi -> RP2040 (8 B)  */
} migry_msg_id_t;

/* INPUT_EVENT key_id */
typedef enum {
    MIGRY_KEY_SW1 = 0u,
    MIGRY_KEY_SW2 = 1u,
    MIGRY_KEY_SW3 = 2u,
    MIGRY_KEY_SW4 = 3u,
    MIGRY_KEY_SW5 = 4u,
    MIGRY_KEY_SW6 = 5u,
    MIGRY_KEY_SW7 = 6u,
    MIGRY_KEY_SW8 = 7u,
    MIGRY_KEY_REC = 8u
} migry_key_id_t;

/* INPUT_EVENT event_type */
typedef enum {
    MIGRY_EVT_PRESS      = 0x01u,
    MIGRY_EVT_RELEASE    = 0x02u,
    MIGRY_EVT_LONG_PRESS = 0x03u
} migry_event_type_t;

/* ACK_HEALTH hw_flags bits */
#define MIGRY_HW_I2S_LOCKED    (1u << 0)
#define MIGRY_HW_USB_STREAMING (1u << 1)
#define MIGRY_HW_MCP23017_OK   (1u << 2)
#define MIGRY_HW_IPS_READY     (1u << 3)
#define MIGRY_HW_LED_ACTIVE    (1u << 4)

/* STATE_SYNC relay bits */
#define MIGRY_RELAY_EFFECT_ON  (1u << 0)
#define MIGRY_RELAY_XSMT_UNMUTE (1u << 1)

/* 0x01 INPUT_EVENT (3 B) */
typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint8_t key_id;
    uint8_t event_type;
} migry_input_event_t;

/* 0x02 ACK_HEALTH (4 B) */
typedef struct __attribute__((packed)) {
    uint8_t last_seq;
    uint8_t hw_flags;
    uint8_t uart_rx_err;
    uint8_t fw_version;
} migry_ack_health_t;

/* 0x10 STATE_SYNC (23 B) */
typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint8_t patch_id;
    uint8_t sw_mask;
    uint8_t pad_mask;
    uint8_t relay;
    uint8_t ips_page;
    uint8_t led_mode;
    char    name[16];
} migry_state_sync_t;

/* 0x11 METER_TICK (8 B) */
typedef struct __attribute__((packed)) {
    uint8_t in1_lvl;
    uint8_t in2_lvl;
    uint8_t in3_lvl;
    uint8_t out_l_lvl;
    uint8_t out_r_lvl;
    uint8_t tuner_note;
    int8_t  tuner_cents;
    uint8_t cpu_pct;
} migry_meter_tick_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(migry_input_event_t) == 3,  "INPUT_EVENT must be 3 bytes");
_Static_assert(sizeof(migry_ack_health_t)  == 4,  "ACK_HEALTH must be 4 bytes");
_Static_assert(sizeof(migry_state_sync_t)  == 23, "STATE_SYNC must be 23 bytes");
_Static_assert(sizeof(migry_meter_tick_t)  == 8,  "METER_TICK must be 8 bytes");
#elif defined(__cplusplus)
static_assert(sizeof(migry_input_event_t) == 3,  "INPUT_EVENT must be 3 bytes");
static_assert(sizeof(migry_ack_health_t)  == 4,  "ACK_HEALTH must be 4 bytes");
static_assert(sizeof(migry_state_sync_t)  == 23, "STATE_SYNC must be 23 bytes");
static_assert(sizeof(migry_meter_tick_t)  == 8,  "METER_TICK must be 8 bytes");
#endif

/* CRC8-SMBUS (poly=0x07, init=0x00) */
static inline uint8_t migry_crc8_smbus(const uint8_t *data, size_t len) {
    uint8_t crc = 0x00u;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8u; ++bit) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x07u) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

#ifdef __cplusplus
}
#endif

#endif /* MIGRY_UART_PROTO_H */
```

---

## 4. `migry-ctrl` ⇔ `migry-dsp` IPC 契約

リアルタイムオーディオ処理（`migry-dsp`）がネットワークやファイル I/O で一切ブロックされないよう、**連続パラメータ・メーターは POSIX 共有メモリ（ロックフリー SeqLock）**、**重いリソースロード（`.nam` / IR `.wav`）は Unix Domain Socket（非リアルタイムスレッド）** に完全分離する。

### 4.1 POSIX 共有メモリ `/dev/shm/migry_rt`

- 所有・生成: `migry-dsp` 起動時に `shm_open("/migry_rt", O_CREAT | O_RDWR, 0660)` で確保・ゼロ初期化する。`migry-ctrl` は `O_RDWR` でマップする。
- 同期方式: **SeqLock**（偶数=安定状態、奇数=書き込み中）。
  - **書き込み側**: `seq` を `+1`（奇数・`memory_order_release`） → データ書き込み → `seq` を `+1`（偶数・`memory_order_release`）。
  - **読み出し側（`migry-dsp` オーディオスレッド）**: `s1 = atomic_load_acquire(&seq)`。奇数なら**スピン待機せず前回キャッシュ値を使用**。偶数ならローカルコピー後 `s2 = atomic_load_acquire(&seq)` を確認し、`s1 == s2` のときのみ新値を採用する。これにより RT スレッドのデッドロック・優先度逆転を構造上ゼロにする。

#### C 構造体定義（`migry_shm_ipc.h`）

```c
#ifndef MIGRY_SHM_IPC_H
#define MIGRY_SHM_IPC_H

#include <stdint.h>

#ifdef __cplusplus
#include <atomic>
using migry_atomic_u32 = std::atomic<uint32_t>;
#else
#include <stdatomic.h>
typedef _Atomic uint32_t migry_atomic_u32;
#endif

#define MIGRY_SHM_NAME     "/migry_rt"
#define MIGRY_SHM_MAGIC    0x4D475259u  /* 'MGRY' */
#define MIGRY_SHM_VERSION  1u
#define MIGRY_MAX_PARAMS   128u

/* Writer: migry-ctrl / Reader: migry-dsp (RT thread) */
typedef struct __attribute__((aligned(64))) {
    migry_atomic_u32 seq;               /* SeqLock: even=stable, odd=writing */
    uint32_t         revision;          /* State JSON revision */
    uint32_t         flags;             /* bit0=bypass, bit1=tuner_active, bit2=limiter_on */
    uint32_t         reserved;
    float            params[MIGRY_MAX_PARAMS];
} migry_param_block_t;

/* Writer: migry-dsp (RT thread) / Reader: migry-ctrl */
typedef struct __attribute__((aligned(64))) {
    migry_atomic_u32 seq;               /* SeqLock: even=stable, odd=writing */
    float            in_peak_db[3];     /* CH1, CH2, CH3 (-96.0 .. 0.0 dBFS) */
    float            out_peak_db[2];    /* OUT_L, OUT_R  (-96.0 .. 0.0 dBFS) */
    uint32_t         clip_mask;         /* bit0..2=IN1..3, bit3..4=OUT_L/R */
    uint8_t          tuner_valid;       /* 0=no signal, 1=locked */
    uint8_t          tuner_note;        /* MIDI note 0..127 (0xFF=invalid) */
    int8_t           tuner_cents;       /* -50 .. +50 cents */
    uint8_t          cpu_load_pct;      /* 0 .. 100 % */
    float            tuner_freq_hz;     /* 検出周波数 (Hz) */
    uint32_t         xrun_count;        /* 起動以降の累積 XRUN 数 */
    uint64_t         dsp_heartbeat_ms;  /* monotonic ms (監視用) */
} migry_meter_block_t;

typedef struct {
    uint32_t            magic;          /* MIGRY_SHM_MAGIC */
    uint32_t            version;        /* MIGRY_SHM_VERSION */
    uint32_t            sample_rate;    /* 48000 */
    uint32_t            period_frames;  /* 64 or 128 */
    uint8_t             _pad[48];       /* 64-byte cacheline alignment */
    migry_param_block_t param_block;
    migry_meter_block_t meter_block;
} migry_shm_layout_t;

/* ParamBlock.params[0..127] インデックス割当（抜粋・固定領域） */
enum {
    /* 0..15: CH1 基本・NAM・IR */
    MIGRY_P_CH1_MUTE          = 0,
    MIGRY_P_CH1_INPUT_GAIN_DB = 1,
    MIGRY_P_CH1_NAM_ENABLED   = 2,
    MIGRY_P_CH1_NAM_IN_TRIM   = 3,
    MIGRY_P_CH1_NAM_OUT_LVL   = 4,
    MIGRY_P_CH1_IR_ENABLED    = 5,
    MIGRY_P_CH1_IR_LEVEL_DB   = 6,
    MIGRY_P_CH1_IR_LOW_CUT    = 7,
    MIGRY_P_CH1_IR_HIGH_CUT   = 8,
    MIGRY_P_CH1_LEVEL_DB      = 9,
    MIGRY_P_CH1_PAN           = 10,

    /* 16..47: CH1 FX 4段（各スロット 8 枠確保） */
    MIGRY_P_FX0_ENABLED       = 16, /* 16..23: Comp */
    MIGRY_P_FX1_ENABLED       = 24, /* 24..31: Drive */
    MIGRY_P_FX2_ENABLED       = 32, /* 32..39: Mod */
    MIGRY_P_FX3_ENABLED       = 40, /* 40..47: Delay/Reverb */

    /* 48..63: CH2 EQ & Mix */
    MIGRY_P_CH2_MUTE          = 48,
    MIGRY_P_CH2_INPUT_GAIN_DB = 49,
    MIGRY_P_CH2_EQ_LOW_DB     = 50,
    MIGRY_P_CH2_EQ_MID_DB     = 51,
    MIGRY_P_CH2_EQ_MID_FREQ   = 52,
    MIGRY_P_CH2_EQ_HIGH_DB    = 53,
    MIGRY_P_CH2_SEND_FX_DB    = 54,
    MIGRY_P_CH2_LEVEL_DB      = 55,
    MIGRY_P_CH2_PAN           = 56,

    /* 64..79: CH3 EQ & Mix */
    MIGRY_P_CH3_MUTE          = 64,
    MIGRY_P_CH3_INPUT_GAIN_DB = 65,
    MIGRY_P_CH3_EQ_LOW_DB     = 66,
    MIGRY_P_CH3_EQ_MID_DB     = 67,
    MIGRY_P_CH3_EQ_MID_FREQ   = 68,
    MIGRY_P_CH3_EQ_HIGH_DB    = 69,
    MIGRY_P_CH3_SEND_FX_DB    = 70,
    MIGRY_P_CH3_LEVEL_DB      = 71,
    MIGRY_P_CH3_PAN           = 72,

    /* 80..95: Master */
    MIGRY_P_MASTER_OUT_DB     = 80,
    MIGRY_P_MASTER_LIM_CEIL   = 81,
    MIGRY_P_MASTER_HP_DB      = 82
    /* 96..127: Phase 2/3 拡張予約領域 */
};

#endif /* MIGRY_SHM_IPC_H */
```

---

### 4.2 Unix Domain Socket `/run/migry-dsp.sock`（非同期リソースロード JSON-RPC）

- 接続方式: `AF_UNIX`, `SOCK_STREAM`、**改行区切り JSON-RPC 2.0（NDJSON）**。
- 処理モデル: `migry-dsp` 内の**非リアルタイムワーカースレッド**（通常優先度、CPU 0/1 実行）がリクエストを受信し、ファイルのディスク読込・メモリ確保・FFT準備を完了させた後、オーディオスレッドへロックフリーキューでポインタを引き渡す。オーディオスレッドは **15 ms クロスフェード** で新旧モデルを無音クリックレスに差し替え、旧インスタンスをワーカースレッド側へ返却して解放する。

#### 1. `load_nam`（`.nam` モデル非同期ロード）

**Request (`migry-ctrl` → `migry-dsp`)**:
```json
{"jsonrpc":"2.0","id":101,"method":"load_nam","params":{"path":"/data/nam/fender_twin_clean.nam","crossfade_ms":15,"revision":43}}
```
- `path`: 空文字 `""` の場合は NAM スロットをアンロード（スルー状態）。
- `crossfade_ms`: 切替クロスフェード時間（既定 `15` ms、範囲 `5..50`）。

**Response (`migry-dsp` → `migry-ctrl`)**:
```json
{"jsonrpc":"2.0","id":101,"result":{"status":"loaded","load_time_ms":38.4,"revision":43}}
```

#### 2. `load_ir`（IR `.wav` 非同期ロード）

**Request (`migry-ctrl` → `migry-dsp`)**:
```json
{"jsonrpc":"2.0","id":102,"method":"load_ir","params":{"path":"/data/ir/2x12_jensen_c12n_48k.wav","crossfade_ms":15,"revision":43}}
```

**Response (`migry-dsp` → `migry-ctrl`)**:
```json
{"jsonrpc":"2.0","id":102,"result":{"status":"loaded","samples":2048,"load_time_ms":4.2,"revision":43}}
```

#### 3. `set_bypass`（ソフトミュート／リレー連動切替）

機械リレー切替時のポップノイズを抑えるため、`migry-ctrl` はリレー制御（RP2040 `STATE_SYNC`）と協調して DSP 側の短時間フェードを指示できる。

**Request (`migry-ctrl` → `migry-dsp`)**:
```json
{"jsonrpc":"2.0","id":103,"method":"set_bypass","params":{"bypass":true,"fade_ms":10,"revision":44}}
```

**Response (`migry-dsp` → `migry-ctrl`)**:
```json
{"jsonrpc":"2.0","id":103,"result":{"status":"ok","bypass":true,"revision":44}}
```

#### 4. エラーレスポンス共通形式

```json
{"jsonrpc":"2.0","id":101,"error":{"code":-32001,"message":"NAM file not found or invalid format"}}
```

| エラーコード | 意味 |
| :--- | :--- |
| `-32600` | 不正な JSON-RPC リクエスト |
| `-32601` | 未定義のメソッド |
| `-32001` | ファイル未検出またはフォーマット不正（`.nam` / `.wav`） |
| `-32002` | サンプルレート不一致（48 kHz 以外の IR） |
| `-32003` | メモリ不足またはロードタイムアウト |
