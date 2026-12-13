# migry v6.0 RP2040-Zero 本番ファームウェア（`firmware/rp2040_main/`）

Raspberry Pi 4B のオーディオブリッジ兼ハードウェア・ダム端末として動作する、RP2040-Zero 向けデュアルコア本番ファームウェアです。

## アーキテクチャ（Core 0 / Core 1 完全分離）

| コア | 担当 | 主な処理 |
| :--- | :--- | :--- |
| **Core 0**（リアルタイム音声） | USB UAC1 + PIO0 I2S Slave | 48 kHz / 24-bit `S24_3LE` 3in/2out + Explicit Async Feedback（10.14固定小数点）、PIO0（30/32命令）+ 6ch 連結ピンポン DMA。I2C/SPI/UART のブロッキング処理ゼロ。 |
| **Core 1**（制御・UI 端末） | UART0 / I2C0 / SPI1 / PIO1 | 460800 bps COBS+CRC8 UART（`PROTOCOL.md` 準拠）、MCP23017（`0x20` Rev.D 安全配列・20msデバウンス・600ms長押し）、37球 WS2812B（輝度上限50%）、ST7789V 240×240 IPS、Pi 死活監視（3000msタイムアウトで `XSMT=LOW` ミュート＋`RELAY=LOW` トゥルーバイパスへ安全退避）。 |

## ファイル構成

```text
firmware/rp2040_main/
├── CMakeLists.txt           # Pico SDK ビルド定義（STDIO USB/UART 無効化）
├── include/
│   ├── migry_config.h       # 全 GPIO ピン・I2C/SPI/UART/音声定数の正本（WIRING_NETLIST.md 準拠）
│   ├── tusb_config.h        # TinyUSB UAC1 3in/2out 設定
│   └── usb_descriptors.h    # UAC1 204バイト記述子定義
├── pio/
│   ├── i2s_slave.pio        # PIO0 I2S Slave（RX: SM0/SM1 14命令, TX: SM2 16命令 = 計30/32命令）
│   └── led_strip.pio        # PIO1 WS2812B 800kHz GRB ドライバ
├── src/
│   ├── main.c               # デュアルコア起動・Core 0 / Core 1 メインループ
│   ├── usb_descriptors.c    # 204バイト UAC1 記述子（Product="migry"、_Static_assert 検証済）
│   ├── i2s_audio.h/.c       # PIO0+DMA+SPSCリング+10.14 Async Feedback+ピーク/クリップメータ
│   ├── protocol.h           # PROTOCOL.md 完全一致の packed C 構造体＋_Static_assert
│   ├── cobs_uart.h/.c       # COBS + CRC8-SMBUS フレーミング・非同期RXパーサ・死活監視
│   ├── mcp23017_io.h/.c     # MCP23017 Rev.D 安全起動・入出力マッピング・デバウンス
│   ├── led_strip.h/.c       # 37球 WS2812B GRB変換・5V電源保護輝度リミッタ（上限128/255）
│   └── ips_display.h/.c     # SPI1 ST7789V 240x240・内蔵5x7フォント・4ページ描画
└── tests/
    └── host_test.c          # Pico SDK 不要のホスト側 C11 単体テストスイート
```

## ホスト側単体テスト（PC / Raspberry Pi 上で実行可能）

Pico SDK なしで、UAC1 記述子・S24_3LE パック/アンパック・10.14 Async Feedback・COBS/CRC8・死活監視・MCP23017 デバウンス・37球 LED 輝度リミッタを検証できます。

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

## RP2040-Zero 向け実機ビルド＆書き込み手順

1. Raspberry Pi Pico SDK（v1.5.1 以降または v2.x）と `arm-none-eabi-gcc`・`cmake` を用意し、`PICO_SDK_PATH` を設定します。
2. `$PICO_SDK_PATH/external/pico_sdk_import.cmake` を本ディレクトリにコピーしてビルドします。

```bash
cd firmware/rp2040_main
cp "$PICO_SDK_PATH/external/pico_sdk_import.cmake" .
cmake -B build -G Ninja
cmake --build build
```

3. RP2040-Zero の `BOOT` ボタンを押しながら USB-C で PC または Pi 4B に接続し、`RPI-RP2` ドライブへ `build/migry_rp2040_main.uf2` をコピーします。
4. 起動直後は **ポップノイズ防止のため `XSMT=LOW`（ミュート）および `RELAY=LOW`（トゥルーバイパス）** で待機し、Pi 側の `migry-ctrl` から `STATE_SYNC (0x10)` を受信すると通常動作へ移行します。
