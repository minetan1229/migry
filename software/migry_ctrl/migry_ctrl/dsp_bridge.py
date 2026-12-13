"""IPC bridge between migry-ctrl and migry-dsp.

Authoritative specification: docs/PROTOCOL.md (Section 4).
- Section 4.1: POSIX Shared Memory `/dev/shm/migry_rt` (SeqLock ParamBlock + MeterBlock)
- Section 4.2: Unix Domain Socket `/run/migry-dsp.sock` (NDJSON JSON-RPC 2.0)

Uses Python 3 standard library only (mmap, struct, asyncio, json, os, time).
"""

from __future__ import annotations

import asyncio
from dataclasses import dataclass
import json
import logging
import mmap
import os
from pathlib import Path
import struct
import time
from typing import Any, Optional

logger = logging.getLogger(__name__)

# SHM layout constants (PROTOCOL.md Section 4.1)
SHM_MAGIC = 0x4D475259  # 'MGRY'
SHM_VERSION = 1
MAX_PARAMS = 128

# Exact 64-byte aligned offsets matching migry_shm_layout_t in C:
# Header:      0 .. 63   (magic, version, sample_rate, period_frames, _pad[48])
# ParamBlock: 64 .. 639  (seq, revision, flags, reserved, float params[128], pad[48]) -> 576 B
# MeterBlock: 640 .. 703 (seq, in_peak_db[3], out_peak_db[2], clip_mask,
#                         tuner_valid, tuner_note, tuner_cents, cpu_load_pct,
#                         tuner_freq_hz, xrun_count, dsp_heartbeat_ms, pad[16]) -> 64 B
OFFSET_HEADER = 0
OFFSET_PARAM_BLOCK = 64
OFFSET_METER_BLOCK = 640
SHM_TOTAL_SIZE = 704

_STRUCT_HEADER = struct.Struct("<IIII")
_STRUCT_U32 = struct.Struct("<I")
_STRUCT_PARAM_BODY = struct.Struct(f"<III{MAX_PARAMS}f")  # revision, flags, reserved, params[128]
_STRUCT_METER_BODY = struct.Struct("<3f2fIBBbBfIQ")       # fields after seq (44 B)

assert _STRUCT_PARAM_BODY.size == 12 + MAX_PARAMS * 4
assert _STRUCT_METER_BODY.size == 44

# ParamBlock flags
SHM_FLAG_BYPASS = 1 << 0
SHM_FLAG_TUNER_ACTIVE = 1 << 1
SHM_FLAG_LIMITER_ON = 1 << 2

# ParamBlock.params[0..127] index mapping (PROTOCOL.md Section 4.1)
P_CH1_MUTE = 0
P_CH1_INPUT_GAIN_DB = 1
P_CH1_NAM_ENABLED = 2
P_CH1_NAM_IN_TRIM = 3
P_CH1_NAM_OUT_LVL = 4
P_CH1_IR_ENABLED = 5
P_CH1_IR_LEVEL_DB = 6
P_CH1_IR_LOW_CUT = 7
P_CH1_IR_HIGH_CUT = 8
P_CH1_LEVEL_DB = 9
P_CH1_PAN = 10
P_CH1_GATE_THRESH = 11
P_CH1_EQ_LOW_DB = 12
P_CH1_EQ_MID_DB = 13
P_CH1_EQ_MID_FREQ = 14
P_CH1_EQ_HIGH_DB = 15

# FX0 (Comp): 16..23
P_FX0_ENABLED = 16
P_FX0_THRESHOLD_DB = 17
P_FX0_RATIO = 18
P_FX0_ATTACK_MS = 19
P_FX0_RELEASE_MS = 20
P_FX0_MAKEUP_DB = 21

# FX1 (Drive): 24..31
P_FX1_ENABLED = 24
P_FX1_DRIVE = 25
P_FX1_TONE = 26
P_FX1_LEVEL = 27
P_FX1_MIX = 28

# FX2 (Mod): 32..39
P_FX2_ENABLED = 32
P_FX2_MODE = 33
P_FX2_RATE_HZ = 34
P_FX2_DEPTH = 35
P_FX2_MIX = 36

# FX3 (Delay/Reverb): 40..47
P_FX3_ENABLED = 40
P_FX3_DELAY_MS = 41
P_FX3_FEEDBACK = 42
P_FX3_DELAY_MIX = 43
P_FX3_REVERB_DECAY = 44
P_FX3_REVERB_MIX = 45

# CH2: 48..63
P_CH2_MUTE = 48
P_CH2_INPUT_GAIN_DB = 49
P_CH2_EQ_LOW_DB = 50
P_CH2_EQ_MID_DB = 51
P_CH2_EQ_MID_FREQ = 52
P_CH2_EQ_HIGH_DB = 53
P_CH2_SEND_FX_DB = 54
P_CH2_LEVEL_DB = 55
P_CH2_PAN = 56
P_CH2_HPF_HZ = 57
P_CH2_COMP_ENABLED = 58

# CH3: 64..79
P_CH3_MUTE = 64
P_CH3_INPUT_GAIN_DB = 65
P_CH3_EQ_LOW_DB = 66
P_CH3_EQ_MID_DB = 67
P_CH3_EQ_MID_FREQ = 68
P_CH3_EQ_HIGH_DB = 69
P_CH3_SEND_FX_DB = 70
P_CH3_LEVEL_DB = 71
P_CH3_PAN = 72

# Master: 80..95
P_MASTER_OUT_DB = 80
P_MASTER_LIM_CEIL = 81
P_MASTER_HP_DB = 82


@dataclass
class MeterReading:
    """Snapshot of migry_meter_block_t."""

    in_db: tuple[float, float, float] = (-96.0, -96.0, -96.0)
    out_db: tuple[float, float] = (-96.0, -96.0)
    clip_mask: int = 0
    tuner_valid: bool = False
    tuner_note: int = 0xFF
    tuner_cents: int = 0
    cpu_pct: int = 0
    tuner_freq_hz: float = 0.0
    xrun_count: int = 0
    dsp_heartbeat_ms: int = 0


def state_to_param_array(state: dict[str, Any]) -> list[float]:
    """Convert State JSON dictionary into the 128-float SHM params array."""
    p = [0.0] * MAX_PARAMS

    ch1 = state["ch1"]
    p[P_CH1_MUTE] = 1.0 if ch1["mute"] else 0.0
    p[P_CH1_INPUT_GAIN_DB] = float(ch1["input_gain_db"])
    p[P_CH1_NAM_ENABLED] = 1.0 if ch1["nam"]["enabled"] else 0.0
    p[P_CH1_NAM_IN_TRIM] = float(ch1["nam"]["input_trim_db"])
    p[P_CH1_NAM_OUT_LVL] = float(ch1["nam"]["output_level_db"])
    p[P_CH1_IR_ENABLED] = 1.0 if ch1["ir"]["enabled"] else 0.0
    p[P_CH1_IR_LEVEL_DB] = float(ch1["ir"]["level_db"])
    p[P_CH1_IR_LOW_CUT] = float(ch1["ir"]["low_cut_hz"])
    p[P_CH1_IR_HIGH_CUT] = float(ch1["ir"]["high_cut_hz"])
    p[P_CH1_LEVEL_DB] = float(ch1["level_db"])
    p[P_CH1_PAN] = float(ch1["pan"])
    ch1_eq = ch1.get("eq", {})
    p[P_CH1_GATE_THRESH] = float(ch1.get("gate_threshold_db", -96.0))
    p[P_CH1_EQ_LOW_DB] = float(ch1_eq.get("low_db", 0.0))
    p[P_CH1_EQ_MID_DB] = float(ch1_eq.get("mid_db", 0.0))
    p[P_CH1_EQ_MID_FREQ] = float(ch1_eq.get("mid_freq_hz", 800.0))
    p[P_CH1_EQ_HIGH_DB] = float(ch1_eq.get("high_db", 0.0))

    fx = ch1["fx"]
    fx0 = fx[0]
    p[P_FX0_ENABLED] = 1.0 if fx0["enabled"] else 0.0
    p[P_FX0_THRESHOLD_DB] = float(fx0["params"]["threshold_db"])
    p[P_FX0_RATIO] = float(fx0["params"]["ratio"])
    p[P_FX0_ATTACK_MS] = float(fx0["params"]["attack_ms"])
    p[P_FX0_RELEASE_MS] = float(fx0["params"]["release_ms"])
    p[P_FX0_MAKEUP_DB] = float(fx0["params"]["makeup_db"])

    fx1 = fx[1]
    p[P_FX1_ENABLED] = 1.0 if fx1["enabled"] else 0.0
    p[P_FX1_DRIVE] = float(fx1["params"]["drive"])
    p[P_FX1_TONE] = float(fx1["params"]["tone"])
    p[P_FX1_LEVEL] = float(fx1["params"]["level"])
    p[P_FX1_MIX] = float(fx1["params"]["mix"])

    fx2 = fx[2]
    p[P_FX2_ENABLED] = 1.0 if fx2["enabled"] else 0.0
    p[P_FX2_MODE] = float(fx2["params"]["mode"])
    p[P_FX2_RATE_HZ] = float(fx2["params"]["rate_hz"])
    p[P_FX2_DEPTH] = float(fx2["params"]["depth"])
    p[P_FX2_MIX] = float(fx2["params"]["mix"])

    fx3 = fx[3]
    p[P_FX3_ENABLED] = 1.0 if fx3["enabled"] else 0.0
    p[P_FX3_DELAY_MS] = float(fx3["params"]["delay_ms"])
    p[P_FX3_FEEDBACK] = float(fx3["params"]["feedback"])
    p[P_FX3_DELAY_MIX] = float(fx3["params"]["delay_mix"])
    p[P_FX3_REVERB_DECAY] = float(fx3["params"]["reverb_decay"])
    p[P_FX3_REVERB_MIX] = float(fx3["params"]["reverb_mix"])

    ch2 = state["ch2"]
    p[P_CH2_MUTE] = 1.0 if ch2["mute"] else 0.0
    p[P_CH2_INPUT_GAIN_DB] = float(ch2["input_gain_db"])
    p[P_CH2_EQ_LOW_DB] = float(ch2["eq"]["low_db"])
    p[P_CH2_EQ_MID_DB] = float(ch2["eq"]["mid_db"])
    p[P_CH2_EQ_MID_FREQ] = float(ch2["eq"]["mid_freq_hz"])
    p[P_CH2_EQ_HIGH_DB] = float(ch2["eq"]["high_db"])
    p[P_CH2_SEND_FX_DB] = float(ch2["send_fx_db"])
    p[P_CH2_LEVEL_DB] = float(ch2["level_db"])
    p[P_CH2_PAN] = float(ch2["pan"])
    p[P_CH2_HPF_HZ] = float(ch2.get("hpf_hz", 80.0))
    p[P_CH2_COMP_ENABLED] = 1.0 if ch2.get("comp_enabled", False) else 0.0

    ch3 = state["ch3"]
    p[P_CH3_MUTE] = 1.0 if ch3["mute"] else 0.0
    p[P_CH3_INPUT_GAIN_DB] = float(ch3["input_gain_db"])
    p[P_CH3_EQ_LOW_DB] = float(ch3["eq"]["low_db"])
    p[P_CH3_EQ_MID_DB] = float(ch3["eq"]["mid_db"])
    p[P_CH3_EQ_MID_FREQ] = float(ch3["eq"]["mid_freq_hz"])
    p[P_CH3_EQ_HIGH_DB] = float(ch3["eq"]["high_db"])
    p[P_CH3_SEND_FX_DB] = float(ch3["send_fx_db"])
    p[P_CH3_LEVEL_DB] = float(ch3["level_db"])
    p[P_CH3_PAN] = float(ch3["pan"])

    master = state["master"]
    p[P_MASTER_OUT_DB] = float(master["output_level_db"])
    p[P_MASTER_LIM_CEIL] = float(master["limiter_ceiling_db"])
    p[P_MASTER_HP_DB] = float(master["hp_level_db"])

    return p


class DspBridge:
    """Bridges migry-ctrl to migry-dsp via POSIX SHM + Unix Domain Socket."""

    def __init__(
        self,
        shm_path: str | Path = "/dev/shm/migry_rt",
        sock_path: str | Path = "/run/migry-dsp.sock",
        mock: bool = False,
        uds_timeout: float = 3.0,
    ) -> None:
        self.shm_path = Path(shm_path)
        self.sock_path = Path(sock_path)
        self.mock = mock
        self.uds_timeout = uds_timeout

        self._shm_fd: Optional[int] = None
        self._mm: Optional[mmap.mmap] = None
        self._last_meter = MeterReading()
        self._rpc_id = 0
        self.mock_rpc_log: list[dict[str, Any]] = []
        self.mock_last_params: Optional[list[float]] = None
        self.mock_last_flags: int = 0
        self.mock_last_revision: int = 0

    @property
    def shm_attached(self) -> bool:
        return self._mm is not None

    def attach_shm(self) -> bool:
        """Attempt to attach to /dev/shm/migry_rt. Returns False gracefully if missing."""
        if self.mock:
            return False
        if self._mm is not None:
            return True
        if not self.shm_path.exists():
            return False
        try:
            fd = os.open(str(self.shm_path), os.O_RDWR)
            try:
                size = os.fstat(fd).st_size
                if size < SHM_TOTAL_SIZE:
                    logger.debug("SHM %s size %d < %d; waiting for migry-dsp", self.shm_path, size, SHM_TOTAL_SIZE)
                    os.close(fd)
                    return False
                mm = mmap.mmap(fd, SHM_TOTAL_SIZE, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE)
                magic, version, _, _ = _STRUCT_HEADER.unpack_from(mm, OFFSET_HEADER)
                if magic != SHM_MAGIC or version != SHM_VERSION:
                    logger.warning(
                        "SHM header mismatch (magic=0x%08X, version=%d); detaching",
                        magic,
                        version,
                    )
                    mm.close()
                    os.close(fd)
                    return False
                self._shm_fd = fd
                self._mm = mm
                logger.info("Attached to POSIX SHM %s", self.shm_path)
                return True
            except Exception:
                os.close(fd)
                raise
        except OSError as exc:
            logger.debug("SHM %s unavailable: %s", self.shm_path, exc)
            return False

    def close(self) -> None:
        if self._mm is not None:
            try:
                self._mm.close()
            except Exception:
                pass
            self._mm = None
        if self._shm_fd is not None:
            try:
                os.close(self._shm_fd)
            except OSError:
                pass
            self._shm_fd = None

    def write_state(self, state: dict[str, Any], tuner_active: bool = False) -> bool:
        """Write current State JSON parameters to SHM ParamBlock using SeqLock."""
        params = state_to_param_array(state)
        revision = int(state.get("revision", 0)) & 0xFFFFFFFF
        flags = 0
        if state.get("bypass", False):
            flags |= SHM_FLAG_BYPASS
        if tuner_active:
            flags |= SHM_FLAG_TUNER_ACTIVE
        if state.get("master", {}).get("limiter_enabled", True):
            flags |= SHM_FLAG_LIMITER_ON

        if self.mock:
            self.mock_last_params = params
            self.mock_last_flags = flags
            self.mock_last_revision = revision
            return True

        if self._mm is None and not self.attach_shm():
            return False
        assert self._mm is not None

        # SeqLock write: odd -> write payload -> even
        (cur_seq,) = _STRUCT_U32.unpack_from(self._mm, OFFSET_PARAM_BLOCK)
        if cur_seq & 1:
            cur_seq = (cur_seq + 1) & 0xFFFFFFFF
        odd_seq = (cur_seq + 1) & 0xFFFFFFFF
        even_seq = (cur_seq + 2) & 0xFFFFFFFF

        _STRUCT_U32.pack_into(self._mm, OFFSET_PARAM_BLOCK, odd_seq)
        _STRUCT_PARAM_BODY.pack_into(self._mm, OFFSET_PARAM_BLOCK + 4, revision, flags, 0, *params)
        _STRUCT_U32.pack_into(self._mm, OFFSET_PARAM_BLOCK, even_seq)
        return True

    def read_meter(self) -> MeterReading:
        """Read MeterBlock from SHM using SeqLock; returns cached/default if unattached."""
        if self.mock:
            return self._last_meter

        if self._mm is None and not self.attach_shm():
            return self._last_meter
        assert self._mm is not None

        for _ in range(3):
            (s1,) = _STRUCT_U32.unpack_from(self._mm, OFFSET_METER_BLOCK)
            if s1 & 1:
                continue
            unpacked = _STRUCT_METER_BODY.unpack_from(self._mm, OFFSET_METER_BLOCK + 4)
            (s2,) = _STRUCT_U32.unpack_from(self._mm, OFFSET_METER_BLOCK)
            if s1 == s2:
                in1, in2, in3, out_l, out_r, clip, t_valid, t_note, t_cents, cpu, t_freq, xrun, hb = unpacked
                self._last_meter = MeterReading(
                    in_db=(float(in1), float(in2), float(in3)),
                    out_db=(float(out_l), float(out_r)),
                    clip_mask=int(clip),
                    tuner_valid=bool(t_valid),
                    tuner_note=int(t_note),
                    tuner_cents=int(t_cents),
                    cpu_pct=int(cpu),
                    tuner_freq_hz=float(t_freq),
                    xrun_count=int(xrun),
                    dsp_heartbeat_ms=int(hb),
                )
                return self._last_meter
        return self._last_meter

    async def _rpc_call(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        self._rpc_id += 1
        req = {
            "jsonrpc": "2.0",
            "id": self._rpc_id,
            "method": method,
            "params": params,
        }

        if self.mock:
            self.mock_rpc_log.append(req)
            if method == "set_bypass":
                return {"status": "ok", "bypass": bool(params.get("bypass", False)), "revision": params.get("revision", 0)}
            return {"status": "loaded", "load_time_ms": 0.1, "revision": params.get("revision", 0)}

        if not self.sock_path.exists():
            logger.debug("DSP UDS %s not present; skipping RPC '%s'", self.sock_path, method)
            return {"status": "offline", "method": method}

        writer: Optional[asyncio.StreamWriter] = None
        try:
            reader, writer = await asyncio.wait_for(
                asyncio.open_unix_connection(str(self.sock_path)),
                timeout=self.uds_timeout,
            )
            payload = (json.dumps(req, separators=(",", ":")) + "\n").encode("utf-8")
            writer.write(payload)
            await writer.drain()

            line = await asyncio.wait_for(reader.readline(), timeout=self.uds_timeout)
            if not line:
                return {"status": "error", "message": "Empty RPC response from migry-dsp"}
            resp = json.loads(line.decode("utf-8"))
            if "error" in resp:
                logger.warning("DSP RPC '%s' returned error: %s", method, resp["error"])
                return {"status": "error", "error": resp["error"]}
            return resp.get("result", {"status": "ok"})
        except Exception as exc:
            logger.warning("DSP RPC '%s' failed: %s", method, exc)
            return {"status": "error", "message": str(exc)}
        finally:
            if writer is not None:
                writer.close()
                try:
                    await writer.wait_closed()
                except Exception:
                    pass

    async def load_nam(self, path: str, crossfade_ms: int = 15, revision: int = 0) -> dict[str, Any]:
        xfade = max(5, min(50, int(crossfade_ms)))
        return await self._rpc_call("load_nam", {"path": path, "crossfade_ms": xfade, "revision": revision})

    async def load_ir(self, path: str, crossfade_ms: int = 15, revision: int = 0) -> dict[str, Any]:
        xfade = max(5, min(50, int(crossfade_ms)))
        return await self._rpc_call("load_ir", {"path": path, "crossfade_ms": xfade, "revision": revision})

    async def set_bypass(self, bypass: bool, fade_ms: int = 10, revision: int = 0) -> dict[str, Any]:
        return await self._rpc_call("set_bypass", {"bypass": bool(bypass), "fade_ms": int(fade_ms), "revision": revision})


def init_shm_file(path: str | Path, sample_rate: int = 48000, period_frames: int = 64) -> None:
    """Helper to create and initialize a valid migry_rt SHM file (for testing)."""
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    buf = bytearray(SHM_TOTAL_SIZE)
    _STRUCT_HEADER.pack_into(buf, OFFSET_HEADER, SHM_MAGIC, SHM_VERSION, sample_rate, period_frames)
    # Initialize MeterBlock with silent defaults (-96 dBFS)
    _STRUCT_METER_BODY.pack_into(
        buf,
        OFFSET_METER_BLOCK + 4,
        -96.0, -96.0, -96.0,
        -96.0, -96.0,
        0, 0, 0xFF, 0, 0, 0.0, 0, int(time.monotonic() * 1000),
    )
    p.write_bytes(bytes(buf))
