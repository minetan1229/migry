#!/usr/bin/env python3
"""migry v6.0 Raspberry Pi 4B bring-up pre-flight diagnostic CLI.

Verifies all 7 runtime subsystems required for Step 6 full-stack bring-up:
  1. Kernel `isolcpus=2,3` in `/proc/cmdline`
  2. PL011 UART `/dev/serial0` -> `ttyAMA0` & no serial-getty conflict
  3. `/data` mount + `system.json` + `presets/001.json` JSON validity
  4. ALSA `migry` UAC1 capture/playback presence (`aplay -l` / `arecord -l`)
  5. `migry-dsp` POSIX SHM magic `0x4D475259` & UDS `get_status` JSON-RPC
  6. `migry-ctrl` HTTP `GET /api/health` & `GET /api/presets`
  7. `systemd` services (`migry-wireless-sw`, `migry-dsp`, `migry-ctrl`)

Uses Python 3 standard library only. Supports `--mock` for CI/host verification
without Raspberry Pi hardware.
"""

from __future__ import annotations

import argparse
from dataclasses import asdict, dataclass
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import urllib.error
import urllib.request

SHM_MAGIC = 0x4D475259  # 'MGRY'
SHM_VERSION = 1
SYSTEMD_SERVICES = (
    "migry-wireless-sw.service",
    "migry-dsp.service",
    "migry-ctrl.service",
)


@dataclass
class CheckResult:
    id: int
    name: str
    status: str  # "PASS", "WARN", "FAIL"
    detail: str


def _run_cmd(cmd: list[str], timeout: float = 3.0) -> tuple[int, str, str]:
    try:
        proc = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
        return proc.returncode, proc.stdout.strip(), proc.stderr.strip()
    except FileNotFoundError:
        return 127, "", f"command not found: {cmd[0]}"
    except subprocess.TimeoutExpired:
        return 124, "", f"command timed out: {' '.join(cmd)}"
    except OSError as exc:
        return 1, "", str(exc)


def check_kernel_isolcpus(mock: bool) -> CheckResult:
    name = "Kernel isolcpus=2,3"
    if mock:
        return CheckResult(
            1,
            name,
            "PASS",
            "mock: isolcpus=2,3 present in /proc/cmdline; isolated=2-3",
        )

    cmdline_path = Path("/proc/cmdline")
    try:
        cmdline = cmdline_path.read_text(encoding="utf-8", errors="replace").strip()
    except OSError as exc:
        return CheckResult(1, name, "FAIL", f"cannot read /proc/cmdline: {exc}")

    tokens = cmdline.split()
    has_isolcpus = "isolcpus=2,3" in tokens
    isolated_str = ""
    isolated_path = Path("/sys/devices/system/cpu/isolated")
    if isolated_path.exists():
        try:
            isolated_str = isolated_path.read_text(encoding="utf-8", errors="replace").strip()
        except OSError:
            isolated_str = ""

    if has_isolcpus:
        extra = f"; isolated={isolated_str}" if isolated_str else ""
        return CheckResult(1, name, "PASS", f"isolcpus=2,3 found in /proc/cmdline{extra}")

    return CheckResult(
        1,
        name,
        "FAIL",
        f"isolcpus=2,3 missing from /proc/cmdline (isolated={isolated_str or 'none'})",
    )


def check_pl011_uart(mock: bool) -> CheckResult:
    name = "PL011 UART0 & getty"
    if mock:
        return CheckResult(
            2,
            name,
            "PASS",
            "mock: /dev/serial0 -> ttyAMA0; no serial console or getty conflict",
        )

    issues: list[str] = []
    warnings: list[str] = []

    serial0 = Path("/dev/serial0")
    if not serial0.exists():
        issues.append("/dev/serial0 not found")
    else:
        resolved = serial0.resolve().name
        if resolved != "ttyAMA0":
            issues.append(f"/dev/serial0 points to {resolved} (expected ttyAMA0 PL011)")

    try:
        cmdline = Path("/proc/cmdline").read_text(encoding="utf-8", errors="replace")
        for bad in ("console=serial0", "console=ttyAMA0"):
            if bad in cmdline:
                issues.append(f"kernel cmdline still contains {bad}")
    except OSError:
        warnings.append("could not inspect /proc/cmdline for serial console")

    for unit in ("serial-getty@ttyAMA0.service", "serial-getty@serial0.service"):
        rc, out, err = _run_cmd(["systemctl", "is-active", unit])
        if rc == 127:
            warnings.append("systemctl not available")
            break
        if out == "active":
            issues.append(f"{unit} is active (conflicts with RP2040 UART0)")

    if issues:
        return CheckResult(2, name, "FAIL", "; ".join(issues))
    if warnings:
        return CheckResult(2, name, "WARN", "; ".join(warnings))
    return CheckResult(2, name, "PASS", "/dev/serial0 -> ttyAMA0; no serial console/getty conflict")


def _is_rw_mount(target_dir: Path) -> tuple[bool, bool, str]:
    """Return (is_mounted, is_rw, fs_type) by inspecting /proc/mounts."""
    resolved = str(target_dir.resolve())
    try:
        mounts = Path("/proc/mounts").read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return False, False, ""

    for line in mounts:
        parts = line.split()
        if len(parts) < 4:
            continue
        _dev, mnt, fstype, opts = parts[0], parts[1], parts[2], parts[3]
        if mnt == resolved:
            opt_set = set(opts.split(","))
            return True, ("rw" in opt_set), fstype
    return False, False, ""


def check_data_store(data_dir: Path, mock: bool) -> CheckResult:
    name = "/data mount & JSON"
    if mock:
        return CheckResult(
            3,
            name,
            "PASS",
            f"mock: {data_dir} mounted ext4 (rw); system.json & presets/001.json valid (schema_version=1)",
        )

    issues: list[str] = []
    warnings: list[str] = []

    if not data_dir.is_dir():
        return CheckResult(3, name, "FAIL", f"{data_dir} directory does not exist")

    mounted, is_rw, fstype = _is_rw_mount(data_dir)
    if not mounted:
        warnings.append(f"{data_dir} is not a dedicated mountpoint")
    elif not is_rw:
        issues.append(f"{data_dir} is mounted read-only ({fstype})")

    sys_json_path = data_dir / "system.json"
    if not sys_json_path.is_file():
        issues.append(f"missing {sys_json_path}")
    else:
        try:
            sys_obj = json.loads(sys_json_path.read_text(encoding="utf-8"))
            if not isinstance(sys_obj, dict):
                issues.append("system.json root is not a JSON object")
        except (OSError, json.JSONDecodeError) as exc:
            issues.append(f"invalid system.json: {exc}")

    preset_path = data_dir / "presets" / "001.json"
    if not preset_path.is_file():
        issues.append(f"missing {preset_path}")
    else:
        try:
            preset_obj = json.loads(preset_path.read_text(encoding="utf-8"))
            if not isinstance(preset_obj, dict):
                issues.append("presets/001.json root is not a JSON object")
            else:
                if preset_obj.get("schema_version") != 1:
                    issues.append(
                        f"presets/001.json schema_version={preset_obj.get('schema_version')!r} (expected 1)"
                    )
                for req_key in ("patch_id", "name", "ch1", "master"):
                    if req_key not in preset_obj:
                        issues.append(f"presets/001.json missing '{req_key}'")
        except (OSError, json.JSONDecodeError) as exc:
            issues.append(f"invalid presets/001.json: {exc}")

    if issues:
        return CheckResult(3, name, "FAIL", "; ".join(issues))
    if warnings:
        return CheckResult(
            3,
            name,
            "WARN",
            f"{'; '.join(warnings)}; system.json & presets/001.json valid",
        )
    return CheckResult(
        3,
        name,
        "PASS",
        f"{data_dir} mounted {fstype} (rw); system.json & presets/001.json valid",
    )


def check_alsa_migry(mock: bool) -> CheckResult:
    name = "ALSA migry UAC1"
    if mock:
        return CheckResult(
            4,
            name,
            "PASS",
            "mock: card 'migry' detected in both aplay -l (2ch out) and arecord -l (3ch in)",
        )

    issues: list[str] = []
    for label, cmd in (("playback", ["aplay", "-l"]), ("capture", ["arecord", "-l"])):
        rc, out, err = _run_cmd(cmd)
        if rc == 127:
            issues.append(f"{cmd[0]} not installed")
            continue
        if rc != 0:
            issues.append(f"{cmd[0]} failed (rc={rc}): {err or out}")
            continue
        if "migry" not in out.lower():
            issues.append(f"'migry' card not found in {cmd[0]} -l ({label})")

    if issues:
        return CheckResult(4, name, "FAIL", "; ".join(issues))
    return CheckResult(4, name, "PASS", "card 'migry' present in aplay -l and arecord -l")


def check_migry_dsp_ipc(shm_path: Path, dsp_sock: Path, mock: bool) -> CheckResult:
    name = "migry-dsp SHM & UDS"
    if mock:
        return CheckResult(
            5,
            name,
            "PASS",
            "mock: SHM magic=0x4D475259 v1 48000Hz/128f; UDS get_status=ok (xrun=0)",
        )

    issues: list[str] = []
    shm_summary = ""
    if not shm_path.exists():
        issues.append(f"SHM file missing: {shm_path}")
    else:
        try:
            with shm_path.open("rb") as fh:
                hdr = fh.read(16)
            if len(hdr) < 16:
                issues.append(f"SHM too short ({len(hdr)} B)")
            else:
                magic, version, sr, period = struct.unpack("<IIII", hdr)
                if magic != SHM_MAGIC:
                    issues.append(f"SHM magic=0x{magic:08X} (expected 0x{SHM_MAGIC:08X})")
                elif version != SHM_VERSION:
                    issues.append(f"SHM version={version} (expected {SHM_VERSION})")
                else:
                    shm_summary = f"SHM magic=0x{magic:08X} v{version} {sr}Hz/{period}f"
        except OSError as exc:
            issues.append(f"cannot read SHM {shm_path}: {exc}")

    uds_summary = ""
    if not dsp_sock.exists():
        issues.append(f"UDS socket missing: {dsp_sock}")
    else:
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
                sock.settimeout(2.0)
                sock.connect(str(dsp_sock))
                req = json.dumps(
                    {"jsonrpc": "2.0", "id": 1, "method": "get_status", "params": {}},
                    separators=(",", ":"),
                ) + "\n"
                sock.sendall(req.encode("utf-8"))
                chunks: list[bytes] = []
                while True:
                    chunk = sock.recv(4096)
                    if not chunk:
                        break
                    chunks.append(chunk)
                    if b"\n" in chunk:
                        break
                raw = b"".join(chunks).split(b"\n", 1)[0].decode("utf-8", errors="replace")
                resp = json.loads(raw)
                res = resp.get("result")
                if not isinstance(res, dict) or res.get("status") != "ok":
                    issues.append(f"UDS get_status unexpected response: {raw[:120]}")
                else:
                    xrun = res.get("xrun_count", res.get("xrun", "?"))
                    uds_summary = f"UDS get_status=ok (xrun={xrun})"
        except (OSError, json.JSONDecodeError) as exc:
            issues.append(f"UDS get_status failed on {dsp_sock}: {exc}")

    if issues:
        return CheckResult(5, name, "FAIL", "; ".join(issues))
    return CheckResult(5, name, "PASS", f"{shm_summary}; {uds_summary}")


def _http_get_json(url: str, timeout: float = 3.0) -> tuple[int, object]:
    req = urllib.request.Request(url, headers={"Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        status = getattr(resp, "status", 200)
        body = resp.read().decode("utf-8", errors="replace")
        return status, json.loads(body)


def check_migry_ctrl_http(ctrl_url: str, mock: bool) -> CheckResult:
    name = "migry-ctrl HTTP API"
    base = ctrl_url.rstrip("/")
    if mock:
        return CheckResult(
            6,
            name,
            "PASS",
            f"mock: GET {base}/api/health=200 ok; GET {base}/api/presets=200 (active_patch_id=1, count=1)",
        )

    issues: list[str] = []
    health_detail = ""
    presets_detail = ""

    try:
        st, data = _http_get_json(f"{base}/api/health")
        if st != 200 or not isinstance(data, dict):
            issues.append(f"/api/health returned HTTP {st} / invalid payload")
        else:
            health_detail = f"/api/health=200 ({data.get('status', 'ok')})"
    except (urllib.error.URLError, OSError, json.JSONDecodeError) as exc:
        issues.append(f"GET {base}/api/health failed: {exc}")

    try:
        st, data = _http_get_json(f"{base}/api/presets")
        if st != 200 or not isinstance(data, dict) or "presets" not in data:
            issues.append(f"/api/presets returned HTTP {st} / missing 'presets'")
        else:
            presets_detail = (
                f"/api/presets=200 (active={data.get('active_patch_id')}, "
                f"count={len(data['presets'])})"
            )
    except (urllib.error.URLError, OSError, json.JSONDecodeError) as exc:
        issues.append(f"GET {base}/api/presets failed: {exc}")

    if issues:
        return CheckResult(6, name, "FAIL", "; ".join(issues))
    return CheckResult(6, name, "PASS", f"{health_detail}; {presets_detail}")


def check_systemd_services(mock: bool) -> CheckResult:
    name = "systemd services"
    if mock:
        return CheckResult(
            7,
            name,
            "PASS",
            "mock: migry-wireless-sw=active, migry-dsp=active, migry-ctrl=active",
        )

    statuses: list[str] = []
    failed: list[str] = []
    for svc in SYSTEMD_SERVICES:
        rc, out, err = _run_cmd(["systemctl", "is-active", svc])
        if rc == 127:
            return CheckResult(7, name, "FAIL", "systemctl not found")
        state = out or err or f"rc={rc}"
        short = svc.removesuffix(".service")
        statuses.append(f"{short}={state}")
        if state != "active":
            failed.append(f"{short}={state}")

    if failed:
        return CheckResult(7, name, "FAIL", ", ".join(statuses))
    return CheckResult(7, name, "PASS", ", ".join(statuses))


def format_table(results: list[CheckResult], mock: bool) -> str:
    mode_label = "MOCK" if mock else "LIVE"
    header = f"migry v6.0 Bring-Up Pre-Flight Diagnostic ({mode_label})"
    id_w = 2
    name_w = max(len("CHECK"), max(len(r.name) for r in results))
    stat_w = 6
    lines = [
        header,
        "=" * len(header),
        f"{'#':>{id_w}}  {'CHECK':<{name_w}}  {'STATUS':<{stat_w}}  DETAIL",
        f"{'-' * id_w}  {'-' * name_w}  {'-' * stat_w}  {'-' * 40}",
    ]
    for r in results:
        lines.append(f"{r.id:>{id_w}}  {r.name:<{name_w}}  {r.status:<{stat_w}}  {r.detail}")

    pass_n = sum(1 for r in results if r.status == "PASS")
    warn_n = sum(1 for r in results if r.status == "WARN")
    fail_n = sum(1 for r in results if r.status == "FAIL")
    overall = "FAIL" if fail_n else ("WARN" if warn_n else "PASS")
    lines.append("")
    lines.append(
        f"Overall: {overall}  (PASS={pass_n}, WARN={warn_n}, FAIL={fail_n}, TOTAL={len(results)})"
    )
    return "\n".join(lines)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="migry v6.0 Raspberry Pi 4B bring-up pre-flight diagnostic CLI"
    )
    parser.add_argument(
        "--mock",
        action="store_true",
        help="Run in mock mode (CI/host testing without Pi hardware)",
    )
    parser.add_argument(
        "--data-dir",
        default="/data",
        help="Path to persistent /data directory (default: /data)",
    )
    parser.add_argument(
        "--shm-path",
        default="/dev/shm/migry_rt",
        help="Path to migry-dsp POSIX shared memory (default: /dev/shm/migry_rt)",
    )
    parser.add_argument(
        "--dsp-sock",
        default="/run/migry-dsp.sock",
        help="Path to migry-dsp Unix Domain Socket (default: /run/migry-dsp.sock)",
    )
    parser.add_argument(
        "--ctrl-url",
        default="http://127.0.0.1:80",
        help="Base URL for migry-ctrl HTTP API (default: http://127.0.0.1:80)",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        dest="as_json",
        help="Emit machine-readable JSON output",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    results = [
        check_kernel_isolcpus(args.mock),
        check_pl011_uart(args.mock),
        check_data_store(Path(args.data_dir), args.mock),
        check_alsa_migry(args.mock),
        check_migry_dsp_ipc(Path(args.shm_path), Path(args.dsp_sock), args.mock),
        check_migry_ctrl_http(args.ctrl_url, args.mock),
        check_systemd_services(args.mock),
    ]

    pass_n = sum(1 for r in results if r.status == "PASS")
    warn_n = sum(1 for r in results if r.status == "WARN")
    fail_n = sum(1 for r in results if r.status == "FAIL")
    overall = "FAIL" if fail_n else ("WARN" if warn_n else "PASS")

    if args.as_json:
        payload = {
            "mode": "mock" if args.mock else "live",
            "overall": overall,
            "counts": {
                "pass": pass_n,
                "warn": warn_n,
                "fail": fail_n,
                "total": len(results),
            },
            "checks": [asdict(r) for r in results],
        }
        print(json.dumps(payload, indent=2, ensure_ascii=False))
    else:
        print(format_table(results, args.mock))

    return 1 if fail_n > 0 else 0


if __name__ == "__main__":
    sys.exit(main())
