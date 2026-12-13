"""Comprehensive unit & integration test suite for migry-ctrl.

Pure Python 3 standard library unittest suite verifying:
1. COBS/CRC8-SMBUS + exact binary byte-level parity for all 4 UART packet types
2. Atomic Write + .bak auto-recovery on corrupted JSON + path-traversal rejection
3. POSIX SHM SeqLock layout + async Unix Domain Socket JSON-RPC 2.0
4. Full asyncio HTTP REST API + RFC 6455 WebSocket round-trip
5. RP2040 INPUT_EVENT -> state update -> STATE_SYNC emission + pop-free bypass sequence
"""

from __future__ import annotations

import asyncio
import base64
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import wave

# Ensure software/migry_ctrl is on sys.path when invoked via `python3 -m unittest discover`
_PKG_ROOT = Path(__file__).resolve().parents[1]
if str(_PKG_ROOT) not in sys.path:
    sys.path.insert(0, str(_PKG_ROOT))

from migry_ctrl.app import MigryControlApp
from migry_ctrl.cobs_uart import (
    AckHealth,
    CobsFrameParser,
    EVT_LONG_PRESS,
    EVT_PRESS,
    HW_I2S_LOCKED,
    HW_MCP23017_OK,
    IPS_PAGE_METER,
    IPS_PAGE_PLAY,
    IPS_PAGE_TUNER,
    InputEvent,
    KEY_REC,
    KEY_SW1,
    KEY_SW7,
    KEY_SW8,
    LED_MODE_REC_PULSE_1HZ,
    LED_MODE_STATIC,
    LED_MODE_TUNER,
    MSG_ACK_HEALTH,
    MSG_INPUT_EVENT,
    MSG_METER_TICK,
    MSG_STATE_SYNC,
    MeterTick,
    MockUartTransport,
    PAD_CH1_MASK,
    PAD_REC_ACTIVE,
    RELAY_EFFECT_ON,
    RELAY_XSMT_UNMUTE,
    StateSync,
    cobs_decode,
    cobs_encode,
    crc8_smbus,
    db_to_u8,
    decode_frame,
    decode_packet,
    encode_frame,
    encode_packet,
)
from migry_ctrl.dsp_bridge import (
    DspBridge,
    OFFSET_METER_BLOCK,
    OFFSET_PARAM_BLOCK,
    P_FX1_DRIVE,
    P_MASTER_OUT_DB,
    SHM_FLAG_BYPASS,
    SHM_FLAG_LIMITER_ON,
    SHM_TOTAL_SIZE,
    init_shm_file,
)
from migry_ctrl.store import (
    StateStore,
    ValidationError,
    default_patch,
    sanitize_filename,
    set_by_path,
    validate_patch_id,
)
from migry_ctrl.web_server import WS_GUID, _read_ws_frame


def _make_test_wav(sample_rate: int = 44100, channels: int = 2, n_frames: int = 256) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        frames = bytearray()
        for i in range(n_frames):
            val = 16000 if i == 0 else 0
            for _ in range(channels):
                frames.extend(struct.pack("<h", val))
        wf.writeframes(bytes(frames))
    return buf.getvalue()


def _build_masked_ws_text_frame(text: str) -> bytes:
    payload = text.encode("utf-8")
    mask = b"\x12\x34\x56\x78"
    masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
    length = len(payload)
    header = bytearray([0x81])
    if length < 126:
        header.append(0x80 | length)
    elif length < 65536:
        header.append(0x80 | 126)
        header.extend(struct.pack("!H", length))
    else:
        header.append(0x80 | 127)
        header.extend(struct.pack("!Q", length))
    header.extend(mask)
    return bytes(header) + masked


async def _http_request(
    port: int,
    method: str,
    path: str,
    body: bytes = b"",
    headers: dict[str, str] | None = None,
) -> tuple[int, dict[str, str], bytes]:
    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    try:
        req_headers = {"Host": f"127.0.0.1:{port}", "Connection": "close"}
        if body:
            req_headers["Content-Length"] = str(len(body))
        if headers:
            req_headers.update(headers)
        lines = [f"{method} {path} HTTP/1.1"] + [f"{k}: {v}" for k, v in req_headers.items()]
        writer.write(("\r\n".join(lines) + "\r\n\r\n").encode("latin-1") + body)
        await writer.drain()

        raw_head = await reader.readuntil(b"\r\n\r\n")
        head_lines = raw_head.decode("latin-1").split("\r\n")
        status_code = int(head_lines[0].split(" ")[1])
        resp_headers: dict[str, str] = {}
        for line in head_lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                resp_headers[k.strip().lower()] = v.strip()
        resp_body = await reader.read()
        return status_code, resp_headers, resp_body
    finally:
        writer.close()
        await writer.wait_closed()


class TestCobsUartProtocol(unittest.TestCase):
    """Verify COBS, CRC8-SMBUS, and byte-level parity with firmware/rp2040_main/src/protocol.h."""

    def test_crc8_smbus_standard_vector(self) -> None:
        # Standard CRC-8/SMBUS check value for b"123456789" is 0xF4
        self.assertEqual(crc8_smbus(b"123456789"), 0xF4)
        self.assertEqual(crc8_smbus(b""), 0x00)

    def test_cobs_roundtrip_and_zero_free(self) -> None:
        vectors = [
            b"",
            b"\x00",
            b"\x00\x00",
            b"\x11\x22\x00\x33",
            b"\x11\x22\x33\x44",
            bytes(range(1, 255)),  # exact 254 non-zero bytes
            bytes(range(1, 255)) + b"\x01\x02",
        ]
        for raw in vectors:
            enc = cobs_encode(raw)
            self.assertNotIn(0x00, enc)
            self.assertEqual(cobs_decode(enc), raw)

    def test_packet_binary_parity_all_four_types(self) -> None:
        # 1. 0x01 INPUT_EVENT (3 B)
        ev = InputEvent(seq=0x2A, key_id=KEY_SW8, event_type=EVT_LONG_PRESS)
        ev_raw = ev.pack()
        self.assertEqual(len(ev_raw), 3)
        self.assertEqual(ev_raw, bytes([0x2A, 0x07, 0x03]))
        wire = encode_packet(ev)
        self.assertEqual(wire[-1], 0x00)
        self.assertEqual(decode_packet(wire[:-1]), ev)

        # 2. 0x02 ACK_HEALTH (4 B)
        ah = AckHealth(last_seq=17, hw_flags=HW_I2S_LOCKED | HW_MCP23017_OK, uart_rx_err=2, fw_version=0x10)
        ah_raw = ah.pack()
        self.assertEqual(len(ah_raw), 4)
        self.assertEqual(ah_raw, bytes([17, 0x05, 2, 0x10]))
        self.assertEqual(ah.fw_version_str, "v1.0")
        self.assertEqual(decode_packet(encode_packet(ah)[:-1]), ah)

        # 3. 0x10 STATE_SYNC (23 B)
        ss = StateSync(
            seq=42,
            patch_id=3,
            sw_mask=0x89,
            pad_mask=PAD_CH1_MASK | PAD_REC_ACTIVE,
            relay=RELAY_EFFECT_ON | RELAY_XSMT_UNMUTE,
            ips_page=IPS_PAGE_METER,
            led_mode=LED_MODE_STATIC,
            name="Clean Twin + Amb",
        )
        ss_raw = ss.pack()
        self.assertEqual(len(ss_raw), 23)
        self.assertEqual(ss_raw[:7], bytes([42, 3, 0x89, 0x09, 0x03, 1, 1]))
        self.assertEqual(ss_raw[7:], b"Clean Twin + Amb")
        self.assertEqual(decode_packet(encode_packet(ss)[:-1]), ss)

        # Verify zero-padding & 16-byte truncation on STATE_SYNC.name
        ss_short = StateSync(0, 1, 0, 0, 0, 0, 0, "Hi")
        self.assertEqual(ss_short.pack()[7:], b"Hi" + b"\x00" * 14)
        ss_long = StateSync(0, 1, 0, 0, 0, 0, 0, "0123456789ABCDEFGH")
        self.assertEqual(ss_long.pack()[7:], b"0123456789ABCDEF")

        # 4. 0x11 METER_TICK (8 B, signed int8_t tuner_cents at offset 6)
        mt = MeterTick(
            in1_lvl=db_to_u8(-96.0),
            in2_lvl=db_to_u8(-48.0),
            in3_lvl=db_to_u8(0.0),
            out_l_lvl=200,
            out_r_lvl=199,
            tuner_note=69,
            tuner_cents=-12,
            cpu_pct=34,
        )
        mt_raw = mt.pack()
        self.assertEqual(len(mt_raw), 8)
        self.assertEqual(mt_raw, bytes([0, 128, 255, 200, 199, 69, 0xF4, 34]))
        self.assertEqual(decode_packet(encode_packet(mt)[:-1]), mt)

    def test_streaming_parser_rejects_bad_crc_and_overflow(self) -> None:
        parser = CobsFrameParser()
        good = encode_packet(InputEvent(seq=1, key_id=KEY_SW1, event_type=EVT_PRESS))

        # Corrupt one byte inside COBS frame
        bad = bytearray(good)
        bad[2] ^= 0xFF
        overflow = b"\x01" * 70 + b"\x00"

        # Feed split across chunks: bad + overflow + good
        stream = bytes(bad) + overflow + good
        received = []
        for i in range(0, len(stream), 3):
            received.extend(parser.feed(stream[i : i + 3]))

        self.assertEqual(len(received), 1)
        self.assertEqual(received[0], InputEvent(seq=1, key_id=KEY_SW1, event_type=EVT_PRESS))
        self.assertEqual(parser.rx_errors, 2)

    def test_mock_uart_loopback(self) -> None:
        a = MockUartTransport()
        b = MockUartTransport()
        a.peer = b
        a.open()
        b.open()
        got = []
        b.set_callback(got.append)
        pkt = StateSync(1, 2, 3, 0, RELAY_EFFECT_ON | RELAY_XSMT_UNMUTE, IPS_PAGE_PLAY, LED_MODE_STATIC, "Loop")
        a.send_packet(pkt)
        self.assertEqual(got, [pkt])


class TestStateStoreAndRecovery(unittest.TestCase):
    """Verify Atomic Write, .bak recovery, path-traversal defense, and validation."""

    def test_atomic_write_and_bak_auto_recovery(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            store = StateStore(tmp)

            # Save v1 then v2 so v1 is preserved in .bak
            p1 = default_patch(1, "Patch V1")
            p1["revision"] = 1
            store.save_patch(1, p1)

            p2 = default_patch(1, "Patch V2")
            p2["revision"] = 2
            store.save_patch(1, p2)

            primary = store.patch_path(1)
            backup = Path(str(primary) + ".bak")
            self.assertTrue(primary.exists())
            self.assertTrue(backup.exists())

            # Simulate power-loss corruption of primary JSON
            primary.write_text("{corrupt truncated json", encoding="utf-8")

            recovered, source = store.load_patch(1)
            self.assertEqual(source, "backup")
            self.assertEqual(recovered["name"], "Patch V1")
            self.assertEqual(recovered["revision"], 1)

            # Primary should now be automatically healed on disk
            healed, source2 = store.load_patch(1)
            self.assertEqual(source2, "primary")
            self.assertEqual(healed["name"], "Patch V1")

    def test_path_traversal_and_validation_rejection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            store = StateStore(tmp)

            for bad_name in ("../evil.nam", "/etc/passwd.nam", "sub/dir.nam", "..\\evil.nam", ".hidden.nam"):
                with self.assertRaises(ValidationError):
                    sanitize_filename(bad_name, ".nam")

            with self.assertRaises(ValidationError):
                store.save_nam_file("../escape.nam", b'{"version":"0.5","architecture":"WaveNet"}')

            with self.assertRaises(ValidationError):
                store.save_nam_file("bad.txt", b'{"version":"0.5"}')

            # Valid NAM upload
            res_nam = store.save_nam_file("fender_twin.nam", b'{"version":"0.5","architecture":"WaveNet","weights":[]}')
            self.assertEqual(res_nam["file"], "fender_twin.nam")
            self.assertTrue((store.nam_dir / "fender_twin.nam").exists())

            # Valid IR upload (44.1 kHz stereo -> resampled to 48 kHz 24-bit mono)
            wav_in = _make_test_wav(sample_rate=44100, channels=2, n_frames=441)
            res_ir = store.save_ir_file("cab_2x12.wav", wav_in)
            self.assertEqual(res_ir["original_sample_rate"], 44100)
            self.assertEqual(res_ir["sample_rate"], 48000)
            self.assertEqual(res_ir["channels"], 1)
            self.assertEqual(res_ir["samples"], 480)
            with wave.open(str(store.ir_dir / "cab_2x12.wav"), "rb") as wf:
                self.assertEqual(wf.getnchannels(), 1)
                self.assertEqual(wf.getsampwidth(), 3)
                self.assertEqual(wf.getframerate(), 48000)

            # Schema & range validation for set_param and patch_id
            state = default_patch(1)
            set_by_path(state, "ch1.fx[1].params.drive", 0.75)
            self.assertAlmostEqual(state["ch1"]["fx"][1]["params"]["drive"], 0.75)

            with self.assertRaises(ValidationError):
                set_by_path(state, "ch1.fx[1].params.drive", 1.5)  # out of [0, 1]
            with self.assertRaises(ValidationError):
                set_by_path(state, "ch1.unknown", 1.0)
            with self.assertRaises(ValidationError):
                set_by_path(state, "ch1.nam.file", "../evil.nam")
            with self.assertRaises(ValidationError):
                validate_patch_id(0)
            with self.assertRaises(ValidationError):
                validate_patch_id(129)
            with self.assertRaises(ValidationError):
                validate_patch_id(True)


class TestDspBridgeIpc(unittest.IsolatedAsyncioTestCase):
    """Verify POSIX SHM SeqLock binary layout and Unix Domain Socket JSON-RPC."""

    async def test_shm_seqlock_and_uds_jsonrpc(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            shm_file = Path(tmp) / "migry_rt"
            sock_file = Path(tmp) / "migry-dsp.sock"

            # Gracefully handles missing SHM before migry-dsp starts
            bridge = DspBridge(shm_path=shm_file, sock_path=sock_file, mock=False)
            self.assertFalse(bridge.attach_shm())
            self.assertEqual(bridge.read_meter().in_db, (-96.0, -96.0, -96.0))

            # Initialize SHM and verify SeqLock write + layout offsets
            init_shm_file(shm_file)
            self.assertTrue(bridge.attach_shm())

            state = default_patch(1)
            state["revision"] = 7
            state["bypass"] = True
            state["ch1"]["fx"][1]["params"]["drive"] = 0.85
            state["master"]["output_level_db"] = -3.5
            self.assertTrue(bridge.write_state(state, tuner_active=False))

            raw = shm_file.read_bytes()
            self.assertEqual(len(raw), SHM_TOTAL_SIZE)
            seq, rev, flags, _ = struct.unpack_from("<IIII", raw, OFFSET_PARAM_BLOCK)
            self.assertEqual(seq % 2, 0)  # Even = stable SeqLock
            self.assertGreaterEqual(seq, 2)
            self.assertEqual(rev, 7)
            self.assertEqual(flags, SHM_FLAG_BYPASS | SHM_FLAG_LIMITER_ON)
            (drive_val,) = struct.unpack_from("<f", raw, OFFSET_PARAM_BLOCK + 16 + P_FX1_DRIVE * 4)
            (out_val,) = struct.unpack_from("<f", raw, OFFSET_PARAM_BLOCK + 16 + P_MASTER_OUT_DB * 4)
            self.assertAlmostEqual(drive_val, 0.85, places=5)
            self.assertAlmostEqual(out_val, -3.5, places=5)

            # Simulate migry-dsp writing MeterBlock
            assert bridge._mm is not None
            struct.pack_into("<I", bridge._mm, OFFSET_METER_BLOCK, 2)
            struct.pack_into(
                "<3f2fIBBbBfIQ",
                bridge._mm,
                OFFSET_METER_BLOCK + 4,
                -12.5, -40.0, -96.0,
                -6.2, -6.4,
                0x01, 1, 69, -3, 28, 439.25, 0, 123456,
            )
            meter = bridge.read_meter()
            self.assertAlmostEqual(meter.in_db[0], -12.5, places=2)
            self.assertTrue(meter.tuner_valid)
            self.assertEqual(meter.tuner_note, 69)
            self.assertEqual(meter.tuner_cents, -3)
            self.assertEqual(meter.cpu_pct, 28)

            # Spin up a mock Unix Domain Socket server to verify JSON-RPC 2.0 NDJSON
            rpc_received = []

            async def _uds_handler(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
                line = await reader.readline()
                req = json.loads(line.decode("utf-8"))
                rpc_received.append(req)
                resp = {"jsonrpc": "2.0", "id": req["id"], "result": {"status": "loaded", "revision": req["params"]["revision"]}}
                writer.write((json.dumps(resp) + "\n").encode("utf-8"))
                await writer.drain()
                writer.close()
                await writer.wait_closed()

            uds_server = await asyncio.start_unix_server(_uds_handler, path=str(sock_file))
            try:
                res = await bridge.load_nam("/data/nam/twin.nam", crossfade_ms=15, revision=7)
                self.assertEqual(res["status"], "loaded")
                self.assertEqual(rpc_received[0]["method"], "load_nam")
                self.assertEqual(rpc_received[0]["params"]["path"], "/data/nam/twin.nam")
            finally:
                uds_server.close()
                await uds_server.wait_closed()
                bridge.close()


class TestControlAppWebAndUart(unittest.IsolatedAsyncioTestCase):
    """End-to-end integration tests for HTTP REST, RFC 6455 WS, and RP2040 UART events."""

    async def asyncSetUp(self) -> None:
        self._tmpdir = tempfile.TemporaryDirectory()
        root = Path(self._tmpdir.name)
        self.data_dir = root / "data"
        self.web_dir = root / "web_ui"
        self.web_dir.mkdir(parents=True)
        (self.web_dir / "index.html").write_text("<h1>migry v6.0</h1>", encoding="utf-8")
        (self.web_dir / "app.js").write_text("console.log('migry');", encoding="utf-8")

        self.app = MigryControlApp(
            data_dir=self.data_dir,
            web_dir=self.web_dir,
            host="127.0.0.1",
            port=0,  # ephemeral port
            mock_uart=True,
            mock_dsp=True,
            bypass_settle_s=0.002,
            enable_background_loops=False,
        )
        await self.app.start()
        self.port = self.app.web.bound_port

    async def asyncTearDown(self) -> None:
        await self.app.stop()
        self._tmpdir.cleanup()

    async def test_http_rest_and_static_endpoints(self) -> None:
        # Static serving + MIME types
        code, headers, body = await _http_request(self.port, "GET", "/")
        self.assertEqual(code, 200)
        self.assertIn("text/html", headers["content-type"])
        self.assertIn(b"migry v6.0", body)

        code, headers, _ = await _http_request(self.port, "GET", "/app.js")
        self.assertEqual(code, 200)
        self.assertIn("javascript", headers["content-type"])

        # Static path traversal blocked
        code, _, _ = await _http_request(self.port, "GET", "/../data/system.json")
        self.assertEqual(code, 403)

        # GET /api/health
        code, _, body = await _http_request(self.port, "GET", "/api/health")
        self.assertEqual(code, 200)
        health = json.loads(body)
        self.assertEqual(health["status"], "ok")
        self.assertEqual(health["active_patch_id"], 1)

        # POST /api/presets/2/save
        code, _, body = await _http_request(
            self.port,
            "POST",
            "/api/presets/2/save",
            body=json.dumps({"name": "JCM800 Crunch"}).encode("utf-8"),
            headers={"Content-Type": "application/json"},
        )
        self.assertEqual(code, 200)
        saved = json.loads(body)
        self.assertEqual(saved["status"], "saved")
        self.assertEqual(saved["patch_id"], 2)
        self.assertEqual(saved["name"], "JCM800 Crunch")

        # GET /api/presets
        code, _, body = await _http_request(self.port, "GET", "/api/presets")
        self.assertEqual(code, 200)
        presets_resp = json.loads(body)
        self.assertEqual(presets_resp["active_patch_id"], 2)
        self.assertTrue(any(p["patch_id"] == 2 and p["name"] == "JCM800 Crunch" for p in presets_resp["presets"]))

        # POST /api/files/nam (multipart/form-data)
        boundary = "----MigryTestBoundary"
        nam_payload = b'{"version":"0.5.0","architecture":"WaveNet","weights":[0.1]}'
        mp_body = (
            f"--{boundary}\r\n"
            f'Content-Disposition: form-data; name="file"; filename="twin_clean.nam"\r\n'
            f"Content-Type: application/octet-stream\r\n\r\n"
        ).encode("latin-1") + nam_payload + f"\r\n--{boundary}--\r\n".encode("latin-1")

        code, _, body = await _http_request(
            self.port,
            "POST",
            "/api/files/nam",
            body=mp_body,
            headers={"Content-Type": f"multipart/form-data; boundary={boundary}"},
        )
        self.assertEqual(code, 201)
        self.assertEqual(json.loads(body)["file"], "twin_clean.nam")

        # POST /api/files/ir (multipart/form-data)
        wav_bytes = _make_test_wav(sample_rate=48000, channels=1, n_frames=128)
        mp_ir = (
            f"--{boundary}\r\n"
            f'Content-Disposition: form-data; name="file"; filename="jensen_2x12.wav"\r\n'
            f"Content-Type: audio/wav\r\n\r\n"
        ).encode("latin-1") + wav_bytes + f"\r\n--{boundary}--\r\n".encode("latin-1")

        code, _, body = await _http_request(
            self.port,
            "POST",
            "/api/files/ir",
            body=mp_ir,
            headers={"Content-Type": f"multipart/form-data; boundary={boundary}"},
        )
        self.assertEqual(code, 201)
        ir_resp = json.loads(body)
        self.assertEqual(ir_resp["file"], "jensen_2x12.wav")
        self.assertEqual(ir_resp["sample_rate"], 48000)
        self.assertEqual(ir_resp["samples"], 128)

    async def test_websocket_rfc6455_roundtrip(self) -> None:
        reader, writer = await asyncio.open_connection("127.0.0.1", self.port)
        try:
            ws_key = base64.b64encode(os.urandom(16)).decode("ascii")
            req = (
                "GET /ws HTTP/1.1\r\n"
                f"Host: 127.0.0.1:{self.port}\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                f"Sec-WebSocket-Key: {ws_key}\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n"
            ).encode("latin-1")
            writer.write(req)
            await writer.drain()

            raw_head = await reader.readuntil(b"\r\n\r\n")
            head_str = raw_head.decode("latin-1")
            self.assertIn("101 Switching Protocols", head_str)
            expected_accept = base64.b64encode(hashlib.sha1((ws_key + WS_GUID).encode("ascii")).digest()).decode("ascii")
            self.assertIn(expected_accept, head_str)

            # 1. Immediate initial state_snapshot
            opcode, payload, _ = await _read_ws_frame(reader)
            self.assertEqual(opcode, 0x1)
            snap0 = json.loads(payload)
            self.assertEqual(snap0["type"], "state_snapshot")
            self.assertIsNone(snap0["req_id"])

            # 2. set_param valid
            writer.write(_build_masked_ws_text_frame(json.dumps({
                "type": "set_param",
                "req_id": "ui-100",
                "path": "ch1.fx[1].params.drive",
                "value": 0.62,
            })))
            await writer.drain()
            _, payload, _ = await _read_ws_frame(reader)
            snap1 = json.loads(payload)
            self.assertEqual(snap1["type"], "state_snapshot")
            self.assertEqual(snap1["req_id"], "ui-100")
            self.assertAlmostEqual(snap1["state"]["ch1"]["fx"][1]["params"]["drive"], 0.62)

            # 3. set_param invalid -> error message
            writer.write(_build_masked_ws_text_frame(json.dumps({
                "type": "set_param",
                "req_id": "ui-101",
                "path": "ch1.unknown",
                "value": 1.0,
            })))
            await writer.drain()
            _, payload, _ = await _read_ws_frame(reader)
            err = json.loads(payload)
            self.assertEqual(err["type"], "error")
            self.assertEqual(err["req_id"], "ui-101")
            self.assertEqual(err["code"], "INVALID_PARAM")

            # 4. toggle_sw (index 1 -> ch1.fx[1].enabled)
            writer.write(_build_masked_ws_text_frame(json.dumps({
                "type": "toggle_sw",
                "req_id": "ui-102",
                "index": 1,
            })))
            await writer.drain()
            _, payload, _ = await _read_ws_frame(reader)
            snap2 = json.loads(payload)
            self.assertEqual(snap2["type"], "state_snapshot")
            self.assertTrue(snap2["state"]["ch1"]["fx"][1]["enabled"])

            # 5. select_patch (patch_id 3)
            writer.write(_build_masked_ws_text_frame(json.dumps({
                "type": "select_patch",
                "req_id": "ui-103",
                "patch_id": 3,
            })))
            await writer.drain()
            _, payload, _ = await _read_ws_frame(reader)
            snap3 = json.loads(payload)
            self.assertEqual(snap3["type"], "state_snapshot")
            self.assertEqual(snap3["state"]["patch_id"], 3)
        finally:
            writer.close()
            await writer.wait_closed()

    async def test_rp2040_input_event_and_pop_free_bypass(self) -> None:
        assert isinstance(self.app.uart, MockUartTransport)
        self.app.uart.sent_packets.clear()

        # 1. SW1 press -> toggles ch1.fx[0].enabled and emits STATE_SYNC with sw_mask bit0 set
        self.app.uart.inject_packet(InputEvent(seq=1, key_id=KEY_SW1, event_type=EVT_PRESS))
        await asyncio.sleep(0.02)
        self.assertTrue(self.app.state["ch1"]["fx"][0]["enabled"])
        sync_pkts = [p for p in self.app.uart.sent_packets if isinstance(p, StateSync)]
        self.assertGreaterEqual(len(sync_pkts), 1)
        self.assertTrue(sync_pkts[-1].sw_mask & (1 << 0))

        # 2. SW7 press -> toggles tuner (ips_page=TUNER, led_mode=TUNER)
        self.app.uart.sent_packets.clear()
        self.app.uart.inject_packet(InputEvent(seq=2, key_id=KEY_SW7, event_type=EVT_PRESS))
        await asyncio.sleep(0.02)
        self.assertTrue(self.app.system_runtime["tuner_active"])
        sync_pkts = [p for p in self.app.uart.sent_packets if isinstance(p, StateSync)]
        self.assertEqual(sync_pkts[-1].ips_page, IPS_PAGE_TUNER)
        self.assertEqual(sync_pkts[-1].led_mode, LED_MODE_TUNER)

        # 3. REC press -> toggles recording (pad_mask bit3 + led_mode=REC_PULSE_1HZ)
        self.app.uart.sent_packets.clear()
        self.app.uart.inject_packet(InputEvent(seq=3, key_id=KEY_REC, event_type=EVT_PRESS))
        await asyncio.sleep(0.02)
        self.assertTrue(self.app.system_runtime["recording"])
        sync_pkts = [p for p in self.app.uart.sent_packets if isinstance(p, StateSync)]
        self.assertTrue(sync_pkts[-1].pad_mask & PAD_REC_ACTIVE)
        self.assertEqual(sync_pkts[-1].led_mode, LED_MODE_REC_PULSE_1HZ)

        # 4. REC long-press -> cycles ips_page
        prev_page = self.app.system_runtime["ips_page"]
        self.app.uart.inject_packet(InputEvent(seq=4, key_id=KEY_REC, event_type=EVT_LONG_PRESS))
        await asyncio.sleep(0.02)
        self.assertEqual(self.app.system_runtime["ips_page"], (prev_page + 1) % 4)

        # 5. SW8 press -> pop-free bypass sequence:
        #    STATE_SYNC #1: XSMT=0, RELAY_EFFECT_ON=1 (muted before relay switch)
        #    STATE_SYNC #2: XSMT=0, RELAY_EFFECT_ON=0 (relay switched while muted)
        #    STATE_SYNC #3: XSMT=1, RELAY_EFFECT_ON=0 (unmuted after relay settled)
        self.app.uart.sent_packets.clear()
        self.app.uart.inject_packet(InputEvent(seq=5, key_id=KEY_SW8, event_type=EVT_PRESS))
        await asyncio.sleep(0.05)
        self.assertTrue(self.app.state["bypass"])
        sync_pkts = [p for p in self.app.uart.sent_packets if isinstance(p, StateSync)]
        self.assertEqual(len(sync_pkts), 3)
        self.assertEqual(sync_pkts[0].relay, RELAY_EFFECT_ON)        # XSMT muted, relay still ON
        self.assertEqual(sync_pkts[1].relay, 0)                      # XSMT muted, relay bypassed
        self.assertEqual(sync_pkts[2].relay, RELAY_XSMT_UNMUTE)      # XSMT unmuted, relay bypassed


if __name__ == "__main__":
    unittest.main()
