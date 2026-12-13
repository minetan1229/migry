# migry-ctrl (Raspberry Pi 4B Control Daemon)

Single Source of Truth control plane for **migry v6.0**, written in **pure Python 3 standard library** (zero third-party pip dependencies) for 64-bit Raspberry Pi OS Lite.

Implements `docs/PROTOCOL.md` (Sections 1–4) with byte-for-byte parity to `firmware/rp2040_main/src/protocol.h`.

## Modules

- `migry_ctrl/cobs_uart.py`: COBS + CRC8-SMBUS framing, packed binary structs (`0x01 INPUT_EVENT`, `0x02 ACK_HEALTH`, `0x10 STATE_SYNC`, `0x11 METER_TICK`), non-blocking `termios` 460800 bps 8N1 serial transport, and mock/loopback transport.
- `migry_ctrl/store.py`: Flat-JSON `/data` store (`system.json`, `presets/001.json..128.json`, `nam/`, `ir/`) with Atomic Write (`tmp` -> `fsync` -> `.bak` -> `os.replace` -> dir `fsync`), automatic `.bak` recovery, path-traversal-safe upload validation, 48 kHz / 24-bit mono IR resampling, and strict parameter schema/range checking.
- `migry_ctrl/dsp_bridge.py`: POSIX shared memory `/dev/shm/migry_rt` SeqLock writer/reader (`migry_shm_layout_t`) and async Unix Domain Socket NDJSON JSON-RPC 2.0 client for `/run/migry-dsp.sock`.
- `migry_ctrl/web_server.py`: Pure-stdlib `asyncio` HTTP/1.1 static server, REST API (`/api/health`, `/api/presets`, `/api/presets/:id/save`, `/api/files/nam`, `/api/files/ir`), and RFC 6455 WebSocket server (`/ws`).
- `migry_ctrl/app.py`: Central state machine coordinating physical RP2040 `INPUT_EVENT`s, WebSocket commands, pop-free bypass sequencing (`XSMT` mute -> relay -> `XSMT` unmute), 1 Hz `STATE_SYNC` keepalive, and 20 Hz `METER_TICK` streaming.

## Installation (Raspberry Pi OS Lite)

Matches `pi_os/setup/systemd/migry-ctrl.service` (`ExecStart=/usr/local/bin/migry-ctrl`):

```bash
sudo install -d /opt/migry
sudo cp -r software/migry_ctrl /opt/migry/migry_ctrl
sudo chmod +x /opt/migry/migry_ctrl/migry-ctrl
sudo ln -sf /opt/migry/migry_ctrl/migry-ctrl /usr/local/bin/migry-ctrl
sudo systemctl daemon-reload
sudo systemctl enable --now migry-ctrl.service
```

## CLI Usage

```bash
./software/migry_ctrl/migry-ctrl \
  --data-dir /tmp/migry_data \
  --web-dir software/web_ui \
  --host 127.0.0.1 \
  --port 8080 \
  --mock-uart \
  --mock-dsp
```

## Verification

```bash
python3 -m unittest discover -s software/migry_ctrl/tests -v
```
