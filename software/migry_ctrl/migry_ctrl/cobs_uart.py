"""COBS + CRC8-SMBUS UART0 binary protocol for Pi <-> RP2040-Zero.

Authoritative specification:
- docs/PROTOCOL.md (Section 3)
- firmware/rp2040_main/src/protocol.h
- firmware/rp2040_main/src/cobs_uart.c

Pure Python 3 standard library implementation (struct, termios, fcntl, os, asyncio).
"""

from __future__ import annotations

import asyncio
from dataclasses import dataclass
import logging
import os
import struct
import termios
from typing import Callable, Optional, Union

logger = logging.getLogger(__name__)

# Physical layer & framing constants (protocol.h)
UART_BAUDRATE = 460800
FRAME_DELIMITER = 0x00
MAX_RAW_FRAME_SIZE = 32
MAX_COBS_FRAME_SIZE = 36
RX_MAX_BUFFER_SIZE = 64

# Message IDs
MSG_INPUT_EVENT = 0x01  # RP2040 -> Pi (3 B)
MSG_ACK_HEALTH = 0x02   # RP2040 -> Pi (4 B)
MSG_STATE_SYNC = 0x10   # Pi -> RP2040 (23 B)
MSG_METER_TICK = 0x11   # Pi -> RP2040 (8 B)

# Fixed payload lengths (bytes)
PAYLOAD_LEN_INPUT_EVENT = 3
PAYLOAD_LEN_ACK_HEALTH = 4
PAYLOAD_LEN_STATE_SYNC = 23
PAYLOAD_LEN_METER_TICK = 8

PAYLOAD_LENGTHS = {
    MSG_INPUT_EVENT: PAYLOAD_LEN_INPUT_EVENT,
    MSG_ACK_HEALTH: PAYLOAD_LEN_ACK_HEALTH,
    MSG_STATE_SYNC: PAYLOAD_LEN_STATE_SYNC,
    MSG_METER_TICK: PAYLOAD_LEN_METER_TICK,
}

# INPUT_EVENT key_id (0..7 = SW1..SW8, 8 = REC)
KEY_SW1 = 0
KEY_SW2 = 1
KEY_SW3 = 2
KEY_SW4 = 3
KEY_SW5 = 4
KEY_SW6 = 5
KEY_SW7 = 6
KEY_SW8 = 7
KEY_REC = 8
KEY_COUNT = 9

# INPUT_EVENT event_type
EVT_PRESS = 0x01
EVT_RELEASE = 0x02
EVT_LONG_PRESS = 0x03

# ACK_HEALTH hw_flags bits
HW_I2S_LOCKED = 1 << 0
HW_USB_STREAMING = 1 << 1
HW_MCP23017_OK = 1 << 2
HW_IPS_READY = 1 << 3
HW_LED_ACTIVE = 1 << 4

# STATE_SYNC pad_mask bits
PAD_CH1_MASK = 1 << 0
PAD_CH2_MASK = 1 << 1
PAD_CH3_MASK = 1 << 2
PAD_REC_ACTIVE = 1 << 3

# STATE_SYNC relay bits
RELAY_EFFECT_ON = 1 << 0
RELAY_XSMT_UNMUTE = 1 << 1

# STATE_SYNC ips_page values
IPS_PAGE_PLAY = 0
IPS_PAGE_METER = 1
IPS_PAGE_TUNER = 2
IPS_PAGE_SYS = 3

# STATE_SYNC led_mode values
LED_MODE_OFF = 0
LED_MODE_STATIC = 1
LED_MODE_VU_METER = 2
LED_MODE_TUNER = 3
LED_MODE_REC_PULSE_1HZ = 4

# METER_TICK sentinel values
TUNER_NOTE_NONE = 0xFF
CPU_PCT_UNKNOWN = 0xFF
PATCH_NAME_LEN = 16

# Packed little-endian struct formats matching protocol.h
_STRUCT_INPUT_EVENT = struct.Struct("<BBB")
_STRUCT_ACK_HEALTH = struct.Struct("<BBBB")
_STRUCT_STATE_SYNC = struct.Struct("<BBBBBBB16s")
_STRUCT_METER_TICK = struct.Struct("<BBBBBBbB")

assert _STRUCT_INPUT_EVENT.size == PAYLOAD_LEN_INPUT_EVENT
assert _STRUCT_ACK_HEALTH.size == PAYLOAD_LEN_ACK_HEALTH
assert _STRUCT_STATE_SYNC.size == PAYLOAD_LEN_STATE_SYNC
assert _STRUCT_METER_TICK.size == PAYLOAD_LEN_METER_TICK


def crc8_smbus(data: Union[bytes, bytearray, memoryview]) -> int:
    """Compute CRC8-SMBUS (poly=0x07, init=0x00, RefIn=false, RefOut=false, XorOut=0x00)."""
    crc = 0x00
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 0x80:
                crc = ((crc << 1) ^ 0x07) & 0xFF
            else:
                crc = (crc << 1) & 0xFF
    return crc


def cobs_encode(data: Union[bytes, bytearray, memoryview]) -> bytes:
    """Encode raw bytes using Consistent Overhead Byte Stuffing (COBS).

    Matches firmware/rp2040_main/src/cobs_uart.c:migry_cobs_encode().
    """
    src = bytes(data)
    src_len = len(src)
    if src_len == 0:
        return b"\x01"

    out = bytearray()
    code_idx = 0
    out.append(0)  # placeholder for first code byte
    code = 1

    for i, b in enumerate(src):
        if b == 0:
            out[code_idx] = code
            code_idx = len(out)
            out.append(0)
            code = 1
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_idx] = code
                if i + 1 < src_len:
                    code_idx = len(out)
                    out.append(0)
                    code = 1
                else:
                    return bytes(out)

    out[code_idx] = code
    return bytes(out)


def cobs_decode(data: Union[bytes, bytearray, memoryview]) -> bytes:
    """Decode a COBS-encoded frame (excluding the trailing 0x00 delimiter).

    Matches firmware/rp2040_main/src/cobs_uart.c:migry_cobs_decode().
    Raises ValueError on malformed COBS input.
    """
    src = bytes(data)
    src_len = len(src)
    if src_len == 0:
        raise ValueError("Empty COBS frame")

    out = bytearray()
    read_idx = 0
    while read_idx < src_len:
        code = src[read_idx]
        read_idx += 1
        if code == 0:
            raise ValueError("Unexpected 0x00 byte in COBS code")

        data_bytes = code - 1
        if read_idx + data_bytes > src_len:
            raise ValueError("Truncated COBS frame")

        for _ in range(data_bytes):
            b = src[read_idx]
            read_idx += 1
            if b == 0:
                raise ValueError("Unexpected 0x00 byte in COBS payload")
            out.append(b)

        if code < 0xFF and read_idx < src_len:
            out.append(0x00)

    return bytes(out)


def db_to_u8(db: float) -> int:
    """Map dBFS value (-96.0 .. 0.0) linearly to uint8 (0 .. 255)."""
    if db <= -96.0:
        return 0
    if db >= 0.0:
        return 255
    return int(round(((db + 96.0) / 96.0) * 255.0))


@dataclass(frozen=True)
class InputEvent:
    """0x01 INPUT_EVENT (RP2040 -> Pi, 3 bytes)."""

    seq: int
    key_id: int
    event_type: int

    MSG_ID = MSG_INPUT_EVENT

    def pack(self) -> bytes:
        return _STRUCT_INPUT_EVENT.pack(
            self.seq & 0xFF,
            self.key_id & 0xFF,
            self.event_type & 0xFF,
        )

    @classmethod
    def unpack(cls, payload: bytes) -> "InputEvent":
        if len(payload) != PAYLOAD_LEN_INPUT_EVENT:
            raise ValueError(f"INPUT_EVENT requires {PAYLOAD_LEN_INPUT_EVENT} bytes, got {len(payload)}")
        seq, key_id, event_type = _STRUCT_INPUT_EVENT.unpack(payload)
        return cls(seq=seq, key_id=key_id, event_type=event_type)


@dataclass(frozen=True)
class AckHealth:
    """0x02 ACK_HEALTH (RP2040 -> Pi, 4 bytes)."""

    last_seq: int
    hw_flags: int
    uart_rx_err: int
    fw_version: int

    MSG_ID = MSG_ACK_HEALTH

    def pack(self) -> bytes:
        return _STRUCT_ACK_HEALTH.pack(
            self.last_seq & 0xFF,
            self.hw_flags & 0xFF,
            self.uart_rx_err & 0xFF,
            self.fw_version & 0xFF,
        )

    @classmethod
    def unpack(cls, payload: bytes) -> "AckHealth":
        if len(payload) != PAYLOAD_LEN_ACK_HEALTH:
            raise ValueError(f"ACK_HEALTH requires {PAYLOAD_LEN_ACK_HEALTH} bytes, got {len(payload)}")
        last_seq, hw_flags, uart_rx_err, fw_version = _STRUCT_ACK_HEALTH.unpack(payload)
        return cls(
            last_seq=last_seq,
            hw_flags=hw_flags,
            uart_rx_err=uart_rx_err,
            fw_version=fw_version,
        )

    @property
    def fw_version_str(self) -> str:
        return f"v{(self.fw_version >> 4) & 0x0F}.{self.fw_version & 0x0F}"


@dataclass(frozen=True)
class StateSync:
    """0x10 STATE_SYNC (Pi -> RP2040, 23 bytes)."""

    seq: int
    patch_id: int
    sw_mask: int
    pad_mask: int
    relay: int
    ips_page: int
    led_mode: int
    name: str

    MSG_ID = MSG_STATE_SYNC

    def pack(self) -> bytes:
        raw_name = self.name.encode("utf-8", errors="replace")[:PATCH_NAME_LEN]
        padded_name = raw_name.ljust(PATCH_NAME_LEN, b"\x00")
        return _STRUCT_STATE_SYNC.pack(
            self.seq & 0xFF,
            self.patch_id & 0xFF,
            self.sw_mask & 0xFF,
            self.pad_mask & 0xFF,
            self.relay & 0xFF,
            self.ips_page & 0xFF,
            self.led_mode & 0xFF,
            padded_name,
        )

    @classmethod
    def unpack(cls, payload: bytes) -> "StateSync":
        if len(payload) != PAYLOAD_LEN_STATE_SYNC:
            raise ValueError(f"STATE_SYNC requires {PAYLOAD_LEN_STATE_SYNC} bytes, got {len(payload)}")
        seq, patch_id, sw_mask, pad_mask, relay, ips_page, led_mode, raw_name = (
            _STRUCT_STATE_SYNC.unpack(payload)
        )
        name = raw_name.rstrip(b"\x00").decode("utf-8", errors="replace")
        return cls(
            seq=seq,
            patch_id=patch_id,
            sw_mask=sw_mask,
            pad_mask=pad_mask,
            relay=relay,
            ips_page=ips_page,
            led_mode=led_mode,
            name=name,
        )


@dataclass(frozen=True)
class MeterTick:
    """0x11 METER_TICK (Pi -> RP2040, 8 bytes)."""

    in1_lvl: int
    in2_lvl: int
    in3_lvl: int
    out_l_lvl: int
    out_r_lvl: int
    tuner_note: int = TUNER_NOTE_NONE
    tuner_cents: int = 0
    cpu_pct: int = CPU_PCT_UNKNOWN

    MSG_ID = MSG_METER_TICK

    def pack(self) -> bytes:
        cents = max(-128, min(127, int(self.tuner_cents)))
        return _STRUCT_METER_TICK.pack(
            max(0, min(255, int(self.in1_lvl))),
            max(0, min(255, int(self.in2_lvl))),
            max(0, min(255, int(self.in3_lvl))),
            max(0, min(255, int(self.out_l_lvl))),
            max(0, min(255, int(self.out_r_lvl))),
            max(0, min(255, int(self.tuner_note))),
            cents,
            max(0, min(255, int(self.cpu_pct))),
        )

    @classmethod
    def unpack(cls, payload: bytes) -> "MeterTick":
        if len(payload) != PAYLOAD_LEN_METER_TICK:
            raise ValueError(f"METER_TICK requires {PAYLOAD_LEN_METER_TICK} bytes, got {len(payload)}")
        in1, in2, in3, out_l, out_r, note, cents, cpu = _STRUCT_METER_TICK.unpack(payload)
        return cls(
            in1_lvl=in1,
            in2_lvl=in2,
            in3_lvl=in3,
            out_l_lvl=out_l,
            out_r_lvl=out_r,
            tuner_note=note,
            tuner_cents=cents,
            cpu_pct=cpu,
        )


Packet = Union[InputEvent, AckHealth, StateSync, MeterTick]

_PACKET_CLASSES = {
    MSG_INPUT_EVENT: InputEvent,
    MSG_ACK_HEALTH: AckHealth,
    MSG_STATE_SYNC: StateSync,
    MSG_METER_TICK: MeterTick,
}


def encode_frame(msg_id: int, payload: bytes) -> bytes:
    """Build `[msg_id | payload | crc8]`, COBS-encode, and append 0x00 delimiter."""
    expected_len = PAYLOAD_LENGTHS.get(msg_id)
    if expected_len is None:
        raise ValueError(f"Unknown msg_id: 0x{msg_id:02X}")
    if len(payload) != expected_len:
        raise ValueError(
            f"Payload length mismatch for msg_id 0x{msg_id:02X}: "
            f"expected {expected_len}, got {len(payload)}"
        )

    body = bytes([msg_id]) + payload
    crc = crc8_smbus(body)
    raw = body + bytes([crc])
    return cobs_encode(raw) + bytes([FRAME_DELIMITER])


def decode_frame(cobs_frame: bytes) -> tuple[int, bytes]:
    """Decode a COBS frame (without trailing 0x00) and verify length + CRC8."""
    raw = cobs_decode(cobs_frame)
    if len(raw) < 2:
        raise ValueError("Decoded frame too short")

    msg_id = raw[0]
    expected_len = PAYLOAD_LENGTHS.get(msg_id)
    if expected_len is None:
        raise ValueError(f"Unknown msg_id: 0x{msg_id:02X}")
    if len(raw) != 1 + expected_len + 1:
        raise ValueError(
            f"Frame length mismatch for msg_id 0x{msg_id:02X}: "
            f"expected {1 + expected_len + 1}, got {len(raw)}"
        )

    expected_crc = crc8_smbus(raw[:-1])
    received_crc = raw[-1]
    if expected_crc != received_crc:
        raise ValueError(
            f"CRC8 mismatch for msg_id 0x{msg_id:02X}: "
            f"expected 0x{expected_crc:02X}, got 0x{received_crc:02X}"
        )

    return msg_id, raw[1:-1]


def encode_packet(packet: Packet) -> bytes:
    """Encode a typed packet dataclass into a COBS-framed wire message."""
    return encode_frame(packet.MSG_ID, packet.pack())


def decode_packet(cobs_frame: bytes) -> Packet:
    """Decode a COBS frame (without trailing 0x00) into a typed packet."""
    msg_id, payload = decode_frame(cobs_frame)
    return _PACKET_CLASSES[msg_id].unpack(payload)


class CobsFrameParser:
    """Streaming COBS frame parser enforcing RX_MAX_BUFFER_SIZE (64 bytes)."""

    def __init__(self) -> None:
        self._buf = bytearray()
        self._overflow = False
        self.rx_errors = 0

    def feed(self, data: bytes) -> list[Packet]:
        """Feed incoming wire bytes and return any complete valid packets."""
        packets: list[Packet] = []
        for b in data:
            if b == FRAME_DELIMITER:
                if self._overflow:
                    self._buf.clear()
                    self._overflow = False
                    self.rx_errors += 1
                    continue
                if not self._buf:
                    continue
                try:
                    pkt = decode_packet(bytes(self._buf))
                    packets.append(pkt)
                except ValueError as exc:
                    self.rx_errors += 1
                    logger.debug("Dropped invalid UART frame: %s", exc)
                finally:
                    self._buf.clear()
            else:
                if self._overflow:
                    continue
                if len(self._buf) >= RX_MAX_BUFFER_SIZE:
                    self._overflow = True
                    self._buf.clear()
                else:
                    self._buf.append(b)
        return packets


PacketCallback = Callable[[Packet], None]


class BaseUartTransport:
    """Abstract transport interface for Pi <-> RP2040 UART0 communication."""

    def __init__(self) -> None:
        self._callback: Optional[PacketCallback] = None
        self.parser = CobsFrameParser()

    def set_callback(self, callback: PacketCallback) -> None:
        self._callback = callback

    def open(self, loop: Optional[asyncio.AbstractEventLoop] = None) -> None:
        raise NotImplementedError

    def close(self) -> None:
        raise NotImplementedError

    def send_frame(self, frame: bytes) -> None:
        raise NotImplementedError

    def send_packet(self, packet: Packet) -> None:
        self.send_frame(encode_packet(packet))

    @property
    def connected(self) -> bool:
        return False


def _configure_serial_fd(fd: int, baudrate: int = UART_BAUDRATE) -> None:
    """Configure an open serial file descriptor to raw 460800 bps 8N1."""
    attrs = termios.tcgetattr(fd)
    # Input flags: disable break, CR->NL, parity, strip, software flow control
    attrs[0] &= ~(
        termios.IGNBRK
        | termios.BRKINT
        | termios.PARMRK
        | termios.ISTRIP
        | termios.INLCR
        | termios.IGNCR
        | termios.ICRNL
        | termios.IXON
        | termios.IXOFF
        | termios.IXANY
    )
    # Output flags: raw output
    attrs[1] &= ~termios.OPOST
    # Control flags: 8N1, enable receiver, ignore modem control lines, no HW flow control
    attrs[2] &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB)
    if hasattr(termios, "CRTSCTS"):
        attrs[2] &= ~termios.CRTSCTS
    attrs[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
    # Local flags: raw non-canonical mode
    attrs[3] &= ~(
        termios.ECHO
        | termios.ECHONL
        | termios.ICANON
        | termios.ISIG
        | termios.IEXTEN
    )
    # Non-blocking read thresholds
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 0

    baud_const = getattr(termios, f"B{baudrate}", None)
    if baud_const is None:
        raise ValueError(f"Unsupported termios baudrate: {baudrate}")
    attrs[4] = baud_const
    attrs[5] = baud_const

    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)


class SerialUartTransport(BaseUartTransport):
    """Non-blocking Linux termios serial transport for /dev/serial0."""

    def __init__(self, device: str = "/dev/serial0", baudrate: int = UART_BAUDRATE) -> None:
        super().__init__()
        self.device = device
        self.baudrate = baudrate
        self._fd: Optional[int] = None
        self._loop: Optional[asyncio.AbstractEventLoop] = None

    @property
    def connected(self) -> bool:
        return self._fd is not None

    def open(self, loop: Optional[asyncio.AbstractEventLoop] = None) -> None:
        if self._fd is not None:
            return
        fd = os.open(self.device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            _configure_serial_fd(fd, self.baudrate)
        except Exception:
            os.close(fd)
            raise
        self._fd = fd
        self._loop = loop
        if loop is not None:
            loop.add_reader(fd, self._on_readable)
        logger.info("Opened UART %s at %d bps 8N1", self.device, self.baudrate)

    def _on_readable(self) -> None:
        if self._fd is None:
            return
        try:
            chunk = os.read(self._fd, 256)
        except BlockingIOError:
            return
        except OSError as exc:
            logger.warning("UART read error on %s: %s", self.device, exc)
            return

        if not chunk:
            return
        for pkt in self.parser.feed(chunk):
            if self._callback is not None:
                self._callback(pkt)

    def send_frame(self, frame: bytes) -> None:
        if self._fd is None:
            return
        view = memoryview(frame)
        total = 0
        while total < len(view):
            try:
                written = os.write(self._fd, view[total:])
                if written <= 0:
                    break
                total += written
            except BlockingIOError:
                logger.warning("UART TX buffer full; dropping remainder of frame")
                break
            except OSError as exc:
                logger.warning("UART write error on %s: %s", self.device, exc)
                break

    def close(self) -> None:
        if self._fd is not None:
            if self._loop is not None:
                try:
                    self._loop.remove_reader(self._fd)
                except Exception:
                    pass
            try:
                os.close(self._fd)
            except OSError:
                pass
            self._fd = None
            self._loop = None


class MockUartTransport(BaseUartTransport):
    """In-memory mock/loopback UART transport for unit tests and headless dev."""

    def __init__(self, peer: Optional["MockUartTransport"] = None) -> None:
        super().__init__()
        self._open = False
        self.peer = peer
        self.sent_frames: list[bytes] = []
        self.sent_packets: list[Packet] = []

    @property
    def connected(self) -> bool:
        return self._open

    def open(self, loop: Optional[asyncio.AbstractEventLoop] = None) -> None:
        self._open = True

    def close(self) -> None:
        self._open = False

    def send_frame(self, frame: bytes) -> None:
        if not self._open:
            return
        self.sent_frames.append(frame)
        if frame.endswith(b"\x00") and len(frame) > 1:
            try:
                self.sent_packets.append(decode_packet(frame[:-1]))
            except ValueError:
                pass
        if self.peer is not None:
            self.peer.feed_bytes(frame)

    def feed_bytes(self, data: bytes) -> list[Packet]:
        packets = self.parser.feed(data)
        for pkt in packets:
            if self._callback is not None:
                self._callback(pkt)
        return packets

    def inject_packet(self, packet: Packet) -> list[Packet]:
        """Encode packet to wire format and feed it through the RX parser."""
        return self.feed_bytes(encode_packet(packet))
