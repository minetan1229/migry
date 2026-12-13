"""Flat-JSON /data persistence store with Atomic Write, .bak recovery, and validation.

Authoritative specification: docs/PROTOCOL.md (Section 1 & Section 2.2).
Uses Python 3 standard library only.
"""

from __future__ import annotations

import copy
from datetime import datetime, timezone
import io
import json
import logging
import math
import os
from pathlib import Path
import re
import struct
from typing import Any, Callable, Optional
import wave

logger = logging.getLogger(__name__)

SCHEMA_VERSION = 1
MIN_PATCH_ID = 1
MAX_PATCH_ID = 128
MAX_NAM_BYTES = 4 * 1024 * 1024   # 4 MB
MAX_IR_BYTES = 8 * 1024 * 1024    # 8 MB
IR_TARGET_SR = 48000
IR_MAX_SAMPLES = 9600             # 200 ms @ 48 kHz
IR_FADEOUT_SAMPLES = 96           # 2 ms fade-out when trimming

_SAFE_FILENAME_RE = re.compile(r"^[A-Za-z0-9_.-]+$")
_COLOR_RE = re.compile(r"^#[0-9A-Fa-f]{6}$")
_PATH_TOKEN_RE = re.compile(r"^([A-Za-z0-9_]+)(?:\[(\d+)\])?$")


class ValidationError(ValueError):
    """Raised when a parameter, patch ID, or uploaded file violates the schema."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


def default_footswitches() -> list[dict[str, Any]]:
    return [
        {"index": 0, "label": "FX1 COMP", "target": "ch1.fx[0].enabled", "mode": "toggle", "color": "#2ECC71"},
        {"index": 1, "label": "FX2 DRV", "target": "ch1.fx[1].enabled", "mode": "toggle", "color": "#E67E22"},
        {"index": 2, "label": "FX3 MOD", "target": "ch1.fx[2].enabled", "mode": "toggle", "color": "#3498DB"},
        {"index": 3, "label": "FX4 AMB", "target": "ch1.fx[3].enabled", "mode": "toggle", "color": "#9B59B6"},
        {"index": 4, "label": "PATCH -", "target": "system.patch_prev", "mode": "momentary", "color": "#95A5A6"},
        {"index": 5, "label": "PATCH +", "target": "system.patch_next", "mode": "momentary", "color": "#95A5A6"},
        {"index": 6, "label": "TUNER", "target": "system.tuner", "mode": "toggle", "color": "#F1C40F"},
        {"index": 7, "label": "BYPASS", "target": "bypass", "mode": "toggle", "color": "#E74C3C"},
    ]


def default_patch(patch_id: int = 1, name: str = "Init Patch") -> dict[str, Any]:
    """Return a valid default State JSON dictionary per PROTOCOL.md Section 1.1/1.2."""
    return {
        "schema_version": SCHEMA_VERSION,
        "revision": 0,
        "patch_id": int(patch_id),
        "name": name[:16],
        "bypass": False,
        "ch1": {
            "pad": False,
            "mute": False,
            "input_gain_db": 0.0,
            "nam": {
                "enabled": False,
                "file": "",
                "input_trim_db": 0.0,
                "output_level_db": 0.0,
            },
            "ir": {
                "enabled": False,
                "file": "",
                "level_db": 0.0,
                "low_cut_hz": 80.0,
                "high_cut_hz": 8500.0,
            },
            "fx": [
                {
                    "slot": 0,
                    "type": "comp",
                    "enabled": False,
                    "params": {
                        "threshold_db": -18.0,
                        "ratio": 4.0,
                        "attack_ms": 10.0,
                        "release_ms": 80.0,
                        "makeup_db": 3.0,
                    },
                },
                {
                    "slot": 1,
                    "type": "drive",
                    "enabled": False,
                    "params": {
                        "drive": 0.45,
                        "tone": 0.55,
                        "level": 0.70,
                        "mix": 1.0,
                    },
                },
                {
                    "slot": 2,
                    "type": "mod",
                    "enabled": False,
                    "params": {
                        "mode": 0,
                        "rate_hz": 0.8,
                        "depth": 0.35,
                        "mix": 0.30,
                    },
                },
                {
                    "slot": 3,
                    "type": "delay_reverb",
                    "enabled": False,
                    "params": {
                        "delay_ms": 380.0,
                        "feedback": 0.30,
                        "delay_mix": 0.22,
                        "reverb_decay": 0.45,
                        "reverb_mix": 0.25,
                    },
                },
            ],
            "level_db": 0.0,
            "pan": 0.0,
        },
        "ch2": {
            "pad": False,
            "mute": False,
            "input_gain_db": 0.0,
            "eq": {
                "low_db": 0.0,
                "mid_db": 0.0,
                "mid_freq_hz": 800.0,
                "high_db": 0.0,
            },
            "send_fx_db": -60.0,
            "level_db": 0.0,
            "pan": 0.0,
        },
        "ch3": {
            "pad": False,
            "mute": False,
            "input_gain_db": 0.0,
            "eq": {
                "low_db": 0.0,
                "mid_db": 0.0,
                "mid_freq_hz": 800.0,
                "high_db": 0.0,
            },
            "send_fx_db": -60.0,
            "level_db": 0.0,
            "pan": 0.0,
        },
        "master": {
            "output_level_db": -6.0,
            "limiter_enabled": True,
            "limiter_ceiling_db": -1.0,
            "hp_level_db": -6.0,
        },
        "footswitches": default_footswitches(),
    }


def default_system_config() -> dict[str, Any]:
    return {
        "schema_version": SCHEMA_VERSION,
        "active_patch_id": 1,
        "wifi_ssid": "migry-v6",
        "led_brightness_pct": 40,
        "tuner_ref_hz": 440.0,
        "wireless_mode": "wifi",
    }


# Strict parameter specifications: path -> (kind, min_val, max_val)
# kind in {"bool", "float", "int", "str", "filename"}
PARAM_SPECS: dict[str, tuple[str, Any, Any]] = {
    "name": ("str", 0, 16),
    "bypass": ("bool", None, None),
    # CH1
    "ch1.pad": ("bool", None, None),
    "ch1.mute": ("bool", None, None),
    "ch1.input_gain_db": ("float", -24.0, 24.0),
    "ch1.nam.enabled": ("bool", None, None),
    "ch1.nam.file": ("filename", ".nam", None),
    "ch1.nam.input_trim_db": ("float", -18.0, 18.0),
    "ch1.nam.output_level_db": ("float", -24.0, 24.0),
    "ch1.ir.enabled": ("bool", None, None),
    "ch1.ir.file": ("filename", ".wav", None),
    "ch1.ir.level_db": ("float", -24.0, 12.0),
    "ch1.ir.low_cut_hz": ("float", 20.0, 500.0),
    "ch1.ir.high_cut_hz": ("float", 2000.0, 20000.0),
    "ch1.level_db": ("float", -60.0, 12.0),
    "ch1.pan": ("float", -1.0, 1.0),
    # CH1 FX0 (comp)
    "ch1.fx[0].enabled": ("bool", None, None),
    "ch1.fx[0].params.threshold_db": ("float", -60.0, 0.0),
    "ch1.fx[0].params.ratio": ("float", 1.0, 20.0),
    "ch1.fx[0].params.attack_ms": ("float", 0.5, 200.0),
    "ch1.fx[0].params.release_ms": ("float", 10.0, 1000.0),
    "ch1.fx[0].params.makeup_db": ("float", -12.0, 24.0),
    # CH1 FX1 (drive)
    "ch1.fx[1].enabled": ("bool", None, None),
    "ch1.fx[1].params.drive": ("float", 0.0, 1.0),
    "ch1.fx[1].params.tone": ("float", 0.0, 1.0),
    "ch1.fx[1].params.level": ("float", 0.0, 1.0),
    "ch1.fx[1].params.mix": ("float", 0.0, 1.0),
    # CH1 FX2 (mod)
    "ch1.fx[2].enabled": ("bool", None, None),
    "ch1.fx[2].params.mode": ("int", 0, 3),
    "ch1.fx[2].params.rate_hz": ("float", 0.05, 20.0),
    "ch1.fx[2].params.depth": ("float", 0.0, 1.0),
    "ch1.fx[2].params.mix": ("float", 0.0, 1.0),
    # CH1 FX3 (delay_reverb)
    "ch1.fx[3].enabled": ("bool", None, None),
    "ch1.fx[3].params.delay_ms": ("float", 10.0, 2000.0),
    "ch1.fx[3].params.feedback": ("float", 0.0, 0.95),
    "ch1.fx[3].params.delay_mix": ("float", 0.0, 1.0),
    "ch1.fx[3].params.reverb_decay": ("float", 0.0, 1.0),
    "ch1.fx[3].params.reverb_mix": ("float", 0.0, 1.0),
    # CH2
    "ch2.pad": ("bool", None, None),
    "ch2.mute": ("bool", None, None),
    "ch2.input_gain_db": ("float", -24.0, 24.0),
    "ch2.eq.low_db": ("float", -12.0, 12.0),
    "ch2.eq.mid_db": ("float", -12.0, 12.0),
    "ch2.eq.mid_freq_hz": ("float", 200.0, 4000.0),
    "ch2.eq.high_db": ("float", -12.0, 12.0),
    "ch2.send_fx_db": ("float", -60.0, 0.0),
    "ch2.level_db": ("float", -60.0, 12.0),
    "ch2.pan": ("float", -1.0, 1.0),
    # CH3
    "ch3.pad": ("bool", None, None),
    "ch3.mute": ("bool", None, None),
    "ch3.input_gain_db": ("float", -24.0, 24.0),
    "ch3.eq.low_db": ("float", -12.0, 12.0),
    "ch3.eq.mid_db": ("float", -12.0, 12.0),
    "ch3.eq.mid_freq_hz": ("float", 200.0, 4000.0),
    "ch3.eq.high_db": ("float", -12.0, 12.0),
    "ch3.send_fx_db": ("float", -60.0, 0.0),
    "ch3.level_db": ("float", -60.0, 12.0),
    "ch3.pan": ("float", -1.0, 1.0),
    # Master
    "master.output_level_db": ("float", -60.0, 6.0),
    "master.limiter_enabled": ("bool", None, None),
    "master.limiter_ceiling_db": ("float", -6.0, 0.0),
    "master.hp_level_db": ("float", -60.0, 0.0),
}

# Add footswitch editable fields
for _i in range(8):
    PARAM_SPECS[f"footswitches[{_i}].label"] = ("str", 0, 8)
    PARAM_SPECS[f"footswitches[{_i}].target"] = ("str", 1, 64)
    PARAM_SPECS[f"footswitches[{_i}].mode"] = ("mode", None, None)
    PARAM_SPECS[f"footswitches[{_i}].color"] = ("color", None, None)


def validate_patch_id(patch_id: Any) -> int:
    """Validate patch_id is an int in 1..128 (rejecting bools)."""
    if isinstance(patch_id, bool) or not isinstance(patch_id, int):
        raise ValidationError("INVALID_PATCH_ID", f"patch_id must be an integer in {MIN_PATCH_ID}..{MAX_PATCH_ID}")
    if patch_id < MIN_PATCH_ID or patch_id > MAX_PATCH_ID:
        raise ValidationError("INVALID_PATCH_ID", f"patch_id {patch_id} out of range ({MIN_PATCH_ID}..{MAX_PATCH_ID})")
    return patch_id


def sanitize_filename(filename: str, allowed_ext: str) -> str:
    """Validate and sanitize an uploaded filename, strictly rejecting path traversal."""
    if not isinstance(filename, str) or not filename.strip():
        raise ValidationError("INVALID_FILENAME", "Filename must be a non-empty string")
    if "\x00" in filename or "/" in filename or "\\" in filename or ".." in filename:
        raise ValidationError("INVALID_FILENAME", f"Path traversal or separator forbidden in '{filename}'")

    cleaned = re.sub(r"[^A-Za-z0-9_.-]", "_", filename.strip())
    if not cleaned or cleaned.startswith(".") or not _SAFE_FILENAME_RE.match(cleaned):
        raise ValidationError("INVALID_FILENAME", f"Invalid filename '{filename}'")

    ext_lower = allowed_ext.lower()
    if not cleaned.lower().endswith(ext_lower):
        raise ValidationError("INVALID_EXTENSION", f"Only '{ext_lower}' files are allowed")
    stem = cleaned[: -len(ext_lower)]
    if not stem:
        raise ValidationError("INVALID_FILENAME", "Filename stem cannot be empty")
    return stem + ext_lower


def validate_param_value(path: str, value: Any) -> Any:
    """Validate a parameter path and value against PROTOCOL.md Section 1.2."""
    spec = PARAM_SPECS.get(path)
    if spec is None:
        raise ValidationError("INVALID_PARAM", f"path '{path}' is not writable")

    kind, lo, hi = spec
    if kind == "bool":
        if not isinstance(value, bool):
            raise ValidationError("INVALID_TYPE", f"path '{path}' requires a boolean")
        return value

    if kind == "float":
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise ValidationError("INVALID_TYPE", f"path '{path}' requires a number")
        fval = float(value)
        if not math.isfinite(fval):
            raise ValidationError("OUT_OF_RANGE", f"path '{path}' must be finite")
        if fval < lo or fval > hi:
            raise ValidationError("OUT_OF_RANGE", f"path '{path}' value {fval} outside [{lo}, {hi}]")
        return fval

    if kind == "int":
        if isinstance(value, bool) or not isinstance(value, int):
            raise ValidationError("INVALID_TYPE", f"path '{path}' requires an integer")
        if value < lo or value > hi:
            raise ValidationError("OUT_OF_RANGE", f"path '{path}' value {value} outside [{lo}, {hi}]")
        return value

    if kind == "str":
        if not isinstance(value, str):
            raise ValidationError("INVALID_TYPE", f"path '{path}' requires a string")
        encoded = value.encode("utf-8")
        if len(encoded) < lo or len(encoded) > hi:
            raise ValidationError("OUT_OF_RANGE", f"path '{path}' UTF-8 length must be {lo}..{hi} bytes")
        return value

    if kind == "filename":
        if not isinstance(value, str):
            raise ValidationError("INVALID_TYPE", f"path '{path}' requires a string")
        if value == "":
            return ""
        return sanitize_filename(value, lo)

    if kind == "mode":
        if value not in ("toggle", "momentary"):
            raise ValidationError("OUT_OF_RANGE", f"path '{path}' must be 'toggle' or 'momentary'")
        return value

    if kind == "color":
        if not isinstance(value, str) or not _COLOR_RE.match(value):
            raise ValidationError("OUT_OF_RANGE", f"path '{path}' must be '#RRGGBB'")
        return value

    raise ValidationError("INVALID_PARAM", f"Unsupported spec for '{path}'")


def _parse_path(path: str) -> list[tuple[str, Optional[int]]]:
    tokens: list[tuple[str, Optional[int]]] = []
    for part in path.split("."):
        m = _PATH_TOKEN_RE.match(part)
        if not m:
            raise ValidationError("INVALID_PARAM", f"Malformed path '{path}'")
        idx = int(m.group(2)) if m.group(2) is not None else None
        tokens.append((m.group(1), idx))
    return tokens


def get_by_path(state: dict[str, Any], path: str) -> Any:
    """Read a value from State JSON using dot/bracket notation."""
    cur: Any = state
    for key, idx in _parse_path(path):
        if not isinstance(cur, dict) or key not in cur:
            raise ValidationError("INVALID_PARAM", f"Unknown path '{path}'")
        cur = cur[key]
        if idx is not None:
            if not isinstance(cur, list) or idx < 0 or idx >= len(cur):
                raise ValidationError("INVALID_PARAM", f"Index out of range in '{path}'")
            cur = cur[idx]
    return cur


def set_by_path(state: dict[str, Any], path: str, value: Any) -> Any:
    """Validate and set a value in State JSON using dot/bracket notation."""
    validated = validate_param_value(path, value)
    tokens = _parse_path(path)
    cur: Any = state
    for key, idx in tokens[:-1]:
        cur = cur[key]
        if idx is not None:
            cur = cur[idx]
    last_key, last_idx = tokens[-1]
    if last_idx is not None:
        cur[last_key][last_idx] = validated
    else:
        cur[last_key] = validated
    return validated


def validate_patch_schema(data: Any) -> bool:
    """Verify minimum structural integrity of a loaded patch JSON."""
    if not isinstance(data, dict):
        return False
    if data.get("schema_version") != SCHEMA_VERSION:
        return False
    pid = data.get("patch_id")
    if isinstance(pid, bool) or not isinstance(pid, int) or not (MIN_PATCH_ID <= pid <= MAX_PATCH_ID):
        return False
    for req in ("ch1", "ch2", "ch3", "master", "footswitches"):
        if req not in data:
            return False
    if not isinstance(data["footswitches"], list) or len(data["footswitches"]) != 8:
        return False
    if not isinstance(data["ch1"].get("fx"), list) or len(data["ch1"]["fx"]) != 4:
        return False
    return True


def validate_system_schema(data: Any) -> bool:
    if not isinstance(data, dict):
        return False
    if data.get("schema_version") != SCHEMA_VERSION:
        return False
    pid = data.get("active_patch_id")
    if isinstance(pid, bool) or not isinstance(pid, int) or not (MIN_PATCH_ID <= pid <= MAX_PATCH_ID):
        return False
    return True


def _fsync_dir(dir_path: Path) -> None:
    try:
        dir_fd = os.open(str(dir_path), os.O_RDONLY)
        try:
            os.fsync(dir_fd)
        finally:
            os.close(dir_fd)
    except OSError as exc:
        logger.debug("Directory fsync skipped for %s: %s", dir_path, exc)


def _write_file_fsync(path: Path, raw: bytes) -> None:
    flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC
    fd = os.open(str(path), flags, 0o644)
    try:
        view = memoryview(raw)
        total = 0
        while total < len(view):
            written = os.write(fd, view[total:])
            if written <= 0:
                raise OSError(f"Short write to {path}")
            total += written
        os.fsync(fd)
    finally:
        os.close(fd)


def atomic_write_bytes(path: Path, raw: bytes, make_backup: bool = False) -> None:
    """Atomically write bytes to `path` (tmp -> fsync -> optional .bak -> replace -> dir fsync)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    if make_backup and path.exists():
        try:
            existing = path.read_bytes()
            bak_path = Path(str(path) + ".bak")
            bak_tmp = Path(str(path) + ".bak.tmp")
            _write_file_fsync(bak_tmp, existing)
            os.replace(str(bak_tmp), str(bak_path))
        except OSError as exc:
            logger.warning("Failed to update backup for %s: %s", path, exc)

    tmp_path = Path(str(path) + ".tmp")
    _write_file_fsync(tmp_path, raw)
    os.replace(str(tmp_path), str(path))
    _fsync_dir(path.parent)


def atomic_write_json(path: Path, data: dict[str, Any], validator: Optional[Callable[[Any], bool]] = None) -> None:
    """PROTOCOL.md Section 1.3 Atomic Write for JSON files with .bak preservation."""
    if validator is not None and not validator(data):
        raise ValidationError("INVALID_SCHEMA", f"Refusing to write invalid JSON schema to {path.name}")

    raw = (json.dumps(data, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    path.parent.mkdir(parents=True, exist_ok=True)

    # Step 2: Back up existing file only if it is valid JSON
    if path.exists():
        try:
            existing_bytes = path.read_bytes()
            existing_obj = json.loads(existing_bytes.decode("utf-8"))
            if validator is None or validator(existing_obj):
                bak_path = Path(str(path) + ".bak")
                bak_tmp = Path(str(path) + ".bak.tmp")
                _write_file_fsync(bak_tmp, existing_bytes)
                os.replace(str(bak_tmp), str(bak_path))
        except Exception as exc:
            logger.warning("Existing %s is corrupt; skipping .bak overwrite (%s)", path.name, exc)

    # Steps 3-6: tmp -> fsync -> replace -> dir fsync
    tmp_path = Path(str(path) + ".tmp")
    _write_file_fsync(tmp_path, raw)
    os.replace(str(tmp_path), str(path))
    _fsync_dir(path.parent)


def load_json_with_recovery(
    path: Path,
    validator: Callable[[Any], bool],
    default_factory: Callable[[], dict[str, Any]],
) -> tuple[dict[str, Any], str]:
    """Load JSON with automatic .bak fallback recovery and default generation.

    Returns (data, source) where source is one of "primary", "backup", "default".
    """
    # 1. Try primary
    if path.exists():
        try:
            obj = json.loads(path.read_text(encoding="utf-8"))
            if validator(obj):
                return obj, "primary"
            logger.warning("Primary %s failed schema validation", path)
        except Exception as exc:
            logger.warning("Primary %s is corrupted: %s", path, exc)

    # 2. Try .bak recovery
    bak_path = Path(str(path) + ".bak")
    if bak_path.exists():
        try:
            obj = json.loads(bak_path.read_text(encoding="utf-8"))
            if validator(obj):
                logger.warning("Recovered %s from backup %s", path.name, bak_path.name)
                atomic_write_json(path, obj, validator=validator)
                return obj, "backup"
            logger.warning("Backup %s failed schema validation", bak_path)
        except Exception as exc:
            logger.warning("Backup %s is corrupted: %s", bak_path, exc)

    # 3. Built-in default fallback
    logger.warning("Using default fallback for %s", path.name)
    return default_factory(), "default"


def _decode_wav_mono_float(raw_wav: bytes) -> tuple[list[float], int]:
    """Decode PCM WAV (8/16/24/32-bit) to mono normalized float samples (-1..1)."""
    try:
        with wave.open(io.BytesIO(raw_wav), "rb") as wf:
            n_channels = wf.getnchannels()
            sampwidth = wf.getsampwidth()
            framerate = wf.getframerate()
            n_frames = wf.getnframes()
            if n_channels < 1 or framerate < 8000 or n_frames < 1:
                raise ValidationError("INVALID_WAV", "Invalid WAV header parameters")
            pcm = wf.readframes(n_frames)
    except ValidationError:
        raise
    except Exception as exc:
        raise ValidationError("INVALID_WAV", f"Failed to parse WAV file: {exc}") from exc

    if sampwidth not in (1, 2, 3, 4):
        raise ValidationError("INVALID_WAV", f"Unsupported WAV sample width: {sampwidth * 8}-bit")

    total_samples = n_frames * n_channels
    if len(pcm) < total_samples * sampwidth:
        raise ValidationError("INVALID_WAV", "Truncated WAV PCM data")

    mono: list[float] = []
    if sampwidth == 1:
        # 8-bit unsigned PCM
        for f in range(n_frames):
            acc = 0.0
            base = f * n_channels
            for ch in range(n_channels):
                acc += (pcm[base + ch] - 128) / 128.0
            mono.append(acc / n_channels)
    elif sampwidth == 2:
        vals = struct.unpack(f"<{total_samples}h", pcm[: total_samples * 2])
        for f in range(n_frames):
            base = f * n_channels
            mono.append(sum(vals[base : base + n_channels]) / (n_channels * 32768.0))
    elif sampwidth == 3:
        for f in range(n_frames):
            acc = 0.0
            base = f * n_channels * 3
            for ch in range(n_channels):
                off = base + ch * 3
                b0, b1, b2 = pcm[off], pcm[off + 1], pcm[off + 2]
                ival = b0 | (b1 << 8) | (b2 << 16)
                if ival & 0x800000:
                    ival -= 0x1000000
                acc += ival / 8388608.0
            mono.append(acc / n_channels)
    else:  # 4 bytes (32-bit signed PCM)
        vals = struct.unpack(f"<{total_samples}i", pcm[: total_samples * 4])
        for f in range(n_frames):
            base = f * n_channels
            mono.append(sum(vals[base : base + n_channels]) / (n_channels * 2147483648.0))

    return mono, framerate


def _resample_linear(samples: list[float], src_sr: int, dst_sr: int) -> list[float]:
    if src_sr == dst_sr or len(samples) <= 1:
        return list(samples)
    ratio = src_sr / float(dst_sr)
    out_len = max(1, int(round(len(samples) * (dst_sr / float(src_sr)))))
    out: list[float] = []
    max_idx = len(samples) - 1
    for i in range(out_len):
        pos = i * ratio
        idx = int(pos)
        frac = pos - idx
        if idx >= max_idx:
            out.append(samples[max_idx])
        else:
            out.append(samples[idx] * (1.0 - frac) + samples[idx + 1] * frac)
    return out


def _encode_wav_24bit_mono(samples: list[float], sample_rate: int = IR_TARGET_SR) -> bytes:
    """Encode mono float samples (-1..1) as 24-bit PCM WAV."""
    pcm = bytearray(len(samples) * 3)
    for i, s in enumerate(samples):
        clamped = max(-1.0, min(0.9999998, s))
        ival = int(round(clamped * 8388607.0))
        if ival < 0:
            ival += 0x1000000
        off = i * 3
        pcm[off] = ival & 0xFF
        pcm[off + 1] = (ival >> 8) & 0xFF
        pcm[off + 2] = (ival >> 16) & 0xFF

    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(3)
        wf.setframerate(sample_rate)
        wf.writeframes(bytes(pcm))
    return buf.getvalue()


class StateStore:
    """Manages /data/{system.json, presets/, nam/, ir/, recordings/}."""

    def __init__(self, data_dir: str | Path = "/data") -> None:
        self.data_dir = Path(data_dir)
        self.presets_dir = self.data_dir / "presets"
        self.nam_dir = self.data_dir / "nam"
        self.ir_dir = self.data_dir / "ir"
        self.recordings_dir = self.data_dir / "recordings"
        self.system_path = self.data_dir / "system.json"
        self.ensure_dirs()

    def ensure_dirs(self) -> None:
        for d in (self.data_dir, self.presets_dir, self.nam_dir, self.ir_dir, self.recordings_dir):
            d.mkdir(parents=True, exist_ok=True)

    def patch_path(self, patch_id: int) -> Path:
        pid = validate_patch_id(patch_id)
        return self.presets_dir / f"{pid:03d}.json"

    def load_system(self) -> dict[str, Any]:
        data, source = load_json_with_recovery(
            self.system_path,
            validator=validate_system_schema,
            default_factory=default_system_config,
        )
        if source == "default" and not self.system_path.exists():
            atomic_write_json(self.system_path, data, validator=validate_system_schema)
        return data

    def save_system(self, config: dict[str, Any]) -> None:
        atomic_write_json(self.system_path, config, validator=validate_system_schema)

    def load_patch(self, patch_id: int) -> tuple[dict[str, Any], str]:
        pid = validate_patch_id(patch_id)
        path = self.patch_path(pid)
        data, source = load_json_with_recovery(
            path,
            validator=validate_patch_schema,
            default_factory=lambda: default_patch(pid, f"Init Patch {pid:03d}" if pid > 1 else "Init Patch"),
        )
        data["patch_id"] = pid
        return data, source

    def save_patch(self, patch_id: int, state: dict[str, Any]) -> dict[str, Any]:
        pid = validate_patch_id(patch_id)
        copy_state = copy.deepcopy(state)
        copy_state["schema_version"] = SCHEMA_VERSION
        copy_state["patch_id"] = pid
        atomic_write_json(self.patch_path(pid), copy_state, validator=validate_patch_schema)
        return copy_state

    def list_presets(self) -> list[dict[str, Any]]:
        """List all saved presets sorted by patch_id."""
        items: list[dict[str, Any]] = []
        if not self.presets_dir.exists():
            return items
        for entry in sorted(self.presets_dir.glob("*.json")):
            stem = entry.stem
            if not stem.isdigit():
                continue
            pid = int(stem)
            if not (MIN_PATCH_ID <= pid <= MAX_PATCH_ID):
                continue
            try:
                obj, _ = self.load_patch(pid)
                mtime = datetime.fromtimestamp(entry.stat().st_mtime, tz=timezone.utc)
                items.append({
                    "patch_id": pid,
                    "name": obj.get("name", f"Patch {pid:03d}"),
                    "updated_at": mtime.strftime("%Y-%m-%dT%H:%M:%SZ"),
                })
            except Exception as exc:
                logger.warning("Skipping unreadable preset %s: %s", entry.name, exc)
        return items

    def save_nam_file(self, filename: str, data: bytes) -> dict[str, Any]:
        """Validate and atomically store an uploaded .nam model."""
        if len(data) == 0:
            raise ValidationError("EMPTY_FILE", "Uploaded .nam file is empty")
        if len(data) > MAX_NAM_BYTES:
            raise ValidationError("FILE_TOO_LARGE", f"NAM file exceeds {MAX_NAM_BYTES} bytes limit")

        safe_name = sanitize_filename(filename, ".nam")
        try:
            parsed = json.loads(data.decode("utf-8"))
        except Exception as exc:
            raise ValidationError("INVALID_NAM", f"NAM file must be valid JSON: {exc}") from exc

        if not isinstance(parsed, dict) or not any(k in parsed for k in ("version", "architecture", "weights")):
            raise ValidationError("INVALID_NAM", "NAM JSON missing required header fields (version/architecture/weights)")

        target = (self.nam_dir / safe_name).resolve()
        if target.parent != self.nam_dir.resolve():
            raise ValidationError("INVALID_FILENAME", "Resolved NAM path escapes /data/nam")

        atomic_write_bytes(target, data, make_backup=False)
        return {
            "status": "uploaded",
            "file": safe_name,
            "size_bytes": len(data),
        }

    def save_ir_file(self, filename: str, data: bytes) -> dict[str, Any]:
        """Validate, resample to 48 kHz 24-bit mono (<= 200 ms), and atomically store IR .wav."""
        if len(data) == 0:
            raise ValidationError("EMPTY_FILE", "Uploaded .wav file is empty")
        if len(data) > MAX_IR_BYTES:
            raise ValidationError("FILE_TOO_LARGE", f"IR file exceeds {MAX_IR_BYTES} bytes limit")

        safe_name = sanitize_filename(filename, ".wav")
        mono, orig_sr = _decode_wav_mono_float(data)
        resampled = _resample_linear(mono, orig_sr, IR_TARGET_SR)

        if len(resampled) > IR_MAX_SAMPLES:
            resampled = resampled[:IR_MAX_SAMPLES]
            fade = min(IR_FADEOUT_SAMPLES, len(resampled))
            for i in range(fade):
                idx = len(resampled) - fade + i
                resampled[idx] *= 1.0 - (i / float(fade))

        out_wav = _encode_wav_24bit_mono(resampled, IR_TARGET_SR)
        target = (self.ir_dir / safe_name).resolve()
        if target.parent != self.ir_dir.resolve():
            raise ValidationError("INVALID_FILENAME", "Resolved IR path escapes /data/ir")

        atomic_write_bytes(target, out_wav, make_backup=False)
        return {
            "status": "uploaded",
            "file": safe_name,
            "original_sample_rate": orig_sr,
            "sample_rate": IR_TARGET_SR,
            "channels": 1,
            "samples": len(resampled),
        }
