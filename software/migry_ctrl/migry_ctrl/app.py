"""Central Source of Truth control daemon state machine for migry v6.0.

Integrates:
- StateStore (/data flat JSON + Atomic Write + .bak recovery)
- BaseUartTransport (RP2040-Zero UART0 COBS + CRC8-SMBUS)
- DspBridge (POSIX SHM SeqLock + Unix Domain Socket JSON-RPC)
- MigryWebServer (HTTP/1.1 static + REST + RFC 6455 WebSocket)
"""

from __future__ import annotations

import asyncio
import copy
import logging
from pathlib import Path
import time
from typing import Any, Optional

from . import __version__
from .cobs_uart import (
    AckHealth,
    BaseUartTransport,
    EVT_LONG_PRESS,
    EVT_PRESS,
    IPS_PAGE_METER,
    IPS_PAGE_PLAY,
    IPS_PAGE_SYS,
    IPS_PAGE_TUNER,
    InputEvent,
    KEY_REC,
    LED_MODE_OFF,
    LED_MODE_REC_PULSE_1HZ,
    LED_MODE_STATIC,
    LED_MODE_TUNER,
    LED_MODE_VU_METER,
    MeterTick,
    MockUartTransport,
    PAD_CH1_MASK,
    PAD_CH2_MASK,
    PAD_CH3_MASK,
    PAD_REC_ACTIVE,
    Packet,
    RELAY_EFFECT_ON,
    RELAY_XSMT_UNMUTE,
    SerialUartTransport,
    StateSync,
    TUNER_NOTE_NONE,
    db_to_u8,
)
from .dsp_bridge import DspBridge
from .store import (
    MAX_PATCH_ID,
    MIN_PATCH_ID,
    StateStore,
    ValidationError,
    get_by_path,
    set_by_path,
    validate_param_value,
    validate_patch_id,
)
from .web_server import MigryWebServer

logger = logging.getLogger(__name__)

METER_INTERVAL_S = 0.05       # 20 Hz
HEARTBEAT_INTERVAL_S = 1.0    # 1 Hz STATE_SYNC keepalive (< 3s RP2040 watchdog)
DEFAULT_BYPASS_SETTLE_S = 0.015  # 15 ms pop-free XSMT / relay settle delay


def _read_pi_temp_c() -> float:
    """Read Raspberry Pi SoC temperature in Celsius if available."""
    try:
        raw = Path("/sys/class/thermal/thermal_zone0/temp").read_text(encoding="utf-8").strip()
        return round(int(raw) / 1000.0, 1)
    except Exception:
        return 0.0


class MigryControlApp:
    """Single Source of Truth controller for migry v6.0."""

    def __init__(
        self,
        data_dir: str | Path = "/data",
        web_dir: str | Path = "/opt/migry/web_ui",
        uart_device: str = "/dev/serial0",
        shm_path: str | Path = "/dev/shm/migry_rt",
        dsp_sock: str | Path = "/run/migry-dsp.sock",
        host: str = "0.0.0.0",
        port: int = 80,
        mock_uart: bool = False,
        mock_dsp: bool = False,
        bypass_settle_s: float = DEFAULT_BYPASS_SETTLE_S,
        enable_background_loops: bool = True,
    ) -> None:
        self.store = StateStore(data_dir=data_dir)
        self.dsp = DspBridge(shm_path=shm_path, sock_path=dsp_sock, mock=mock_dsp)
        self.uart: BaseUartTransport = (
            MockUartTransport() if mock_uart else SerialUartTransport(device=uart_device)
        )
        self.web = MigryWebServer(app=self, host=host, port=port, web_dir=web_dir)

        self.bypass_settle_s = bypass_settle_s
        self.enable_background_loops = enable_background_loops

        # Load persistent system config and active patch
        self.system_config: dict[str, Any] = self.store.load_system()
        active_id = int(self.system_config.get("active_patch_id", 1))
        self.state: dict[str, Any]
        self.state, _ = self.store.load_patch(active_id)

        # Runtime system state (not persisted inside patch JSON)
        self.system_runtime: dict[str, Any] = {
            "tuner_active": False,
            "recording": False,
            "ips_page": IPS_PAGE_PLAY,
            "wireless_mode": self.system_config.get("wireless_mode", "wifi"),
        }
        self._led_mode_override: Optional[int] = None
        self.xsmt_unmuted: bool = True
        self.rp2040_health: Optional[AckHealth] = None
        self.rp2040_last_seen_ms: int = 0

        self._loop: Optional[asyncio.AbstractEventLoop] = None
        self._tasks: list[asyncio.Task[Any]] = []
        self._bypass_lock = asyncio.Lock()
        self._running = False

    async def start(self) -> None:
        self._loop = asyncio.get_running_loop()
        self._running = True

        # Open UART transport (gracefully degrade if device absent on non-Pi hosts)
        self.uart.set_callback(self._on_uart_packet)
        try:
            self.uart.open(loop=self._loop)
        except OSError as exc:
            logger.warning("UART device unavailable (%s); continuing without hardware UART", exc)

        # Attach SHM if migry-dsp is already running
        self.dsp.attach_shm()
        self.dsp.write_state(self.state, tuner_active=self.system_runtime["tuner_active"])

        # Start HTTP/WS server
        await self.web.start()

        # Emit initial STATE_SYNC to RP2040
        self.send_state_sync()

        # Start background tasks (20 Hz meter loop + 1 Hz STATE_SYNC heartbeat)
        if self.enable_background_loops:
            self._tasks.append(asyncio.create_task(self._meter_loop(), name="migry-meter-20hz"))
            self._tasks.append(asyncio.create_task(self._heartbeat_loop(), name="migry-state-heartbeat"))

    async def stop(self) -> None:
        self._running = False
        for task in self._tasks:
            task.cancel()
        if self._tasks:
            await asyncio.gather(*self._tasks, return_exceptions=True)
            self._tasks.clear()

        await self.web.stop()
        self.uart.close()
        self.dsp.close()

    def _bump_revision(self) -> int:
        rev = (int(self.state.get("revision", 0)) + 1) & 0xFFFFFFFF
        self.state["revision"] = rev
        return rev

    def _compute_sw_mask(self) -> int:
        mask = 0
        for sw in self.state.get("footswitches", []):
            idx = int(sw.get("index", 0))
            if not (0 <= idx <= 7):
                continue
            target = sw.get("target", "")
            lit = False
            if target == "bypass":
                lit = not bool(self.state.get("bypass", False))
            elif target == "system.tuner":
                lit = bool(self.system_runtime.get("tuner_active", False))
            elif target in ("system.patch_prev", "system.patch_next"):
                lit = False
            else:
                try:
                    lit = bool(get_by_path(self.state, target))
                except ValidationError:
                    lit = False
            if lit:
                mask |= 1 << idx
        return mask

    def _compute_pad_mask(self) -> int:
        mask = 0
        if self.state["ch1"].get("pad", False):
            mask |= PAD_CH1_MASK
        if self.state["ch2"].get("pad", False):
            mask |= PAD_CH2_MASK
        if self.state["ch3"].get("pad", False):
            mask |= PAD_CH3_MASK
        if self.system_runtime.get("recording", False):
            mask |= PAD_REC_ACTIVE
        return mask

    def _compute_relay_byte(self) -> int:
        relay = 0
        if not bool(self.state.get("bypass", False)):
            relay |= RELAY_EFFECT_ON
        if self.xsmt_unmuted:
            relay |= RELAY_XSMT_UNMUTE
        return relay

    def _compute_led_mode(self) -> int:
        if self.system_runtime.get("recording", False):
            return LED_MODE_REC_PULSE_1HZ
        if self.system_runtime.get("tuner_active", False):
            return LED_MODE_TUNER
        if self._led_mode_override is not None:
            return self._led_mode_override
        if self.state.get("bypass", False):
            return LED_MODE_OFF
        if self.system_runtime.get("ips_page") == IPS_PAGE_METER:
            return LED_MODE_VU_METER
        return LED_MODE_STATIC

    def build_state_sync(self) -> StateSync:
        return StateSync(
            seq=int(self.state.get("revision", 0)) & 0xFF,
            patch_id=int(self.state.get("patch_id", 1)),
            sw_mask=self._compute_sw_mask(),
            pad_mask=self._compute_pad_mask(),
            relay=self._compute_relay_byte(),
            ips_page=int(self.system_runtime.get("ips_page", IPS_PAGE_PLAY)),
            led_mode=self._compute_led_mode(),
            name=str(self.state.get("name", "Init Patch")),
        )

    def send_state_sync(self) -> StateSync:
        pkt = self.build_state_sync()
        self.uart.send_packet(pkt)
        return pkt

    def build_state_snapshot(self, req_id: Any = None) -> dict[str, Any]:
        sys_info = copy.deepcopy(self.system_runtime)
        sys_info["led_mode"] = self._compute_led_mode()
        sys_info["rp2040_ok"] = (
            self.rp2040_health is not None
            and (int(time.time() * 1000) - self.rp2040_last_seen_ms) < 5000
        )
        return {
            "type": "state_snapshot",
            "req_id": req_id,
            "state": copy.deepcopy(self.state),
            "system": sys_info,
        }

    def get_health(self) -> dict[str, Any]:
        return {
            "status": "ok",
            "version": __version__,
            "active_patch_id": self.state["patch_id"],
            "revision": self.state["revision"],
            "bypass": self.state["bypass"],
            "uart_connected": self.uart.connected,
            "dsp_shm_attached": self.dsp.shm_attached,
            "ws_clients": self.web.client_count,
            "rp2040": (
                {
                    "last_seq": self.rp2040_health.last_seq,
                    "hw_flags": self.rp2040_health.hw_flags,
                    "uart_rx_err": self.rp2040_health.uart_rx_err,
                    "fw_version": self.rp2040_health.fw_version_str,
                    "last_seen_ms": self.rp2040_last_seen_ms,
                }
                if self.rp2040_health is not None
                else None
            ),
        }

    async def set_bypass_safe(self, bypass: bool, req_id: Any = None) -> None:
        """Pop-free bypass sequencing: XSMT mute -> relay switch -> XSMT unmute."""
        async with self._bypass_lock:
            target_bypass = bool(bypass)
            rev = self._bump_revision()

            # Step 1: Soft-mute DAC (XSMT=0) and notify DSP to fade
            self.xsmt_unmuted = False
            self.send_state_sync()
            await self.dsp.set_bypass(target_bypass, fade_ms=10, revision=rev)
            if self.bypass_settle_s > 0:
                await asyncio.sleep(self.bypass_settle_s)

            # Step 2: Switch mechanical bypass relay while XSMT remains muted
            self.state["bypass"] = target_bypass
            self.dsp.write_state(self.state, tuner_active=self.system_runtime["tuner_active"])
            self.send_state_sync()
            if self.bypass_settle_s > 0:
                await asyncio.sleep(self.bypass_settle_s)

            # Step 3: Unmute DAC (XSMT=1) and broadcast finalized state
            self.xsmt_unmuted = True
            self.send_state_sync()
            await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))

    async def handle_set_param(self, path: str, value: Any, req_id: Any = None) -> None:
        if path == "system.tuner":
            if not isinstance(value, bool):
                raise ValidationError("INVALID_TYPE", "Parameter 'system.tuner' expects bool")
            self.system_runtime["tuner_active"] = value
            self.system_runtime["ips_page"] = IPS_PAGE_TUNER if value else IPS_PAGE_PLAY
            self._bump_revision()
            self.dsp.write_state(self.state, tuner_active=value)
            self.send_state_sync()
            await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))
            return

        if path == "system.ips_page":
            if isinstance(value, bool) or not isinstance(value, int) or not (0 <= value <= 3):
                raise ValidationError("OUT_OF_RANGE", "Parameter 'system.ips_page' expects int 0..3")
            self.system_runtime["ips_page"] = value
            self._bump_revision()
            self.send_state_sync()
            await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))
            return

        if path == "system.led_mode":
            if isinstance(value, bool) or not isinstance(value, int) or not (0 <= value <= 4):
                raise ValidationError("OUT_OF_RANGE", "Parameter 'system.led_mode' expects int 0..4")
            self._led_mode_override = value
            self._bump_revision()
            self.send_state_sync()
            await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))
            return

        validated = validate_param_value(path, value)
        if path == "bypass":
            await self.set_bypass_safe(bool(validated), req_id=req_id)
            return

        set_by_path(self.state, path, validated)
        rev = self._bump_revision()
        self.dsp.write_state(self.state, tuner_active=self.system_runtime["tuner_active"])

        # Async resource loading via UDS if NAM or IR file path changed
        if path == "ch1.nam.file":
            full_path = str(self.store.nam_dir / validated) if validated else ""
            await self.dsp.load_nam(full_path, crossfade_ms=15, revision=rev)
        elif path == "ch1.ir.file":
            full_path = str(self.store.ir_dir / validated) if validated else ""
            await self.dsp.load_ir(full_path, crossfade_ms=15, revision=rev)

        self.send_state_sync()
        await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))

    async def handle_select_patch(self, patch_id: Any, req_id: Any = None) -> None:
        pid = validate_patch_id(patch_id)
        prev_rev = int(self.state.get("revision", 0))
        loaded, _ = self.store.load_patch(pid)
        loaded["revision"] = (prev_rev + 1) & 0xFFFFFFFF
        self.state = loaded

        self.system_config["active_patch_id"] = pid
        self.store.save_system(self.system_config)

        self.dsp.write_state(self.state, tuner_active=self.system_runtime["tuner_active"])

        # Trigger async NAM & IR load for the newly selected patch
        nam_file = self.state["ch1"]["nam"].get("file", "")
        ir_file = self.state["ch1"]["ir"].get("file", "")
        nam_path = str(self.store.nam_dir / nam_file) if nam_file else ""
        ir_path = str(self.store.ir_dir / ir_file) if ir_file else ""
        await self.dsp.load_nam(nam_path, crossfade_ms=15, revision=self.state["revision"])
        await self.dsp.load_ir(ir_path, crossfade_ms=15, revision=self.state["revision"])

        self.send_state_sync()
        await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))

    async def handle_save_preset(self, patch_id: Any, name: Optional[str] = None) -> dict[str, Any]:
        pid = validate_patch_id(patch_id)
        if name is not None:
            validated_name = validate_param_value("name", name)
            self.state["name"] = validated_name
        rev = self._bump_revision()
        self.state["patch_id"] = pid
        self.store.save_patch(pid, self.state)

        self.system_config["active_patch_id"] = pid
        self.store.save_system(self.system_config)

        self.send_state_sync()
        await self.web.broadcast_json(self.build_state_snapshot(req_id=None))
        return {
            "status": "saved",
            "patch_id": pid,
            "revision": rev,
            "name": self.state["name"],
        }

    async def handle_toggle_sw(self, index: Any, req_id: Any = None) -> None:
        if isinstance(index, bool) or not isinstance(index, int) or not (0 <= index <= 7):
            raise ValidationError("INVALID_SW_INDEX", "Footswitch index must be integer 0..7")

        sw = self.state["footswitches"][index]
        target = sw.get("target", "")

        if target == "bypass":
            await self.set_bypass_safe(not bool(self.state.get("bypass", False)), req_id=req_id)
            return

        if target == "system.patch_prev":
            cur = int(self.state["patch_id"])
            nxt = MAX_PATCH_ID if cur <= MIN_PATCH_ID else cur - 1
            await self.handle_select_patch(nxt, req_id=req_id)
            return

        if target == "system.patch_next":
            cur = int(self.state["patch_id"])
            nxt = MIN_PATCH_ID if cur >= MAX_PATCH_ID else cur + 1
            await self.handle_select_patch(nxt, req_id=req_id)
            return

        if target == "system.tuner":
            tuner_on = not bool(self.system_runtime["tuner_active"])
            self.system_runtime["tuner_active"] = tuner_on
            self.system_runtime["ips_page"] = IPS_PAGE_TUNER if tuner_on else IPS_PAGE_PLAY
            self._bump_revision()
            self.dsp.write_state(self.state, tuner_active=tuner_on)
            self.send_state_sync()
            await self.web.broadcast_json(self.build_state_snapshot(req_id=req_id))
            return

        current = get_by_path(self.state, target)
        if not isinstance(current, bool):
            raise ValidationError("INVALID_SW_TARGET", f"Target '{target}' is not toggleable")
        await self.handle_set_param(target, not current, req_id=req_id)

    def _on_uart_packet(self, pkt: Packet) -> None:
        if isinstance(pkt, AckHealth):
            self.rp2040_health = pkt
            self.rp2040_last_seen_ms = int(time.time() * 1000)
            return

        if isinstance(pkt, InputEvent):
            if self._loop is not None and self._loop.is_running():
                self._loop.create_task(self.handle_input_event(pkt))

    async def handle_input_event(self, event: InputEvent) -> None:
        """Process RP2040 physical button INPUT_EVENT."""
        if 0 <= event.key_id <= 7:
            if event.event_type == EVT_PRESS:
                await self.handle_toggle_sw(event.key_id, req_id=None)
            return

        if event.key_id == KEY_REC:
            if event.event_type == EVT_PRESS:
                self.system_runtime["recording"] = not bool(self.system_runtime["recording"])
                self._bump_revision()
                self.send_state_sync()
                await self.web.broadcast_json(self.build_state_snapshot(req_id=None))
            elif event.event_type == EVT_LONG_PRESS:
                cur_page = int(self.system_runtime.get("ips_page", IPS_PAGE_PLAY))
                self.system_runtime["ips_page"] = (cur_page + 1) % 4
                self._bump_revision()
                self.send_state_sync()
                await self.web.broadcast_json(self.build_state_snapshot(req_id=None))

    async def _meter_loop(self) -> None:
        while self._running:
            try:
                reading = self.dsp.read_meter()
                tick = MeterTick(
                    in1_lvl=db_to_u8(reading.in_db[0]),
                    in2_lvl=db_to_u8(reading.in_db[1]),
                    in3_lvl=db_to_u8(reading.in_db[2]),
                    out_l_lvl=db_to_u8(reading.out_db[0]),
                    out_r_lvl=db_to_u8(reading.out_db[1]),
                    tuner_note=reading.tuner_note if reading.tuner_valid else TUNER_NOTE_NONE,
                    tuner_cents=max(-50, min(50, reading.tuner_cents)),
                    cpu_pct=reading.cpu_pct,
                )
                self.uart.send_packet(tick)

                if self.web.client_count > 0:
                    ws_meter = {
                        "type": "meter",
                        "ts_ms": int(time.time() * 1000),
                        "in_db": [round(v, 1) for v in reading.in_db],
                        "out_db": [round(v, 1) for v in reading.out_db],
                        "clip_mask": reading.clip_mask,
                        "tuner": {
                            "valid": reading.tuner_valid,
                            "note": reading.tuner_note,
                            "cents": reading.tuner_cents,
                            "freq_hz": round(reading.tuner_freq_hz, 2),
                        },
                        "sys": {
                            "cpu_pct": reading.cpu_pct,
                            "temp_c": _read_pi_temp_c(),
                            "xrun": reading.xrun_count,
                        },
                    }
                    await self.web.broadcast_json(ws_meter)
            except asyncio.CancelledError:
                break
            except Exception as exc:
                logger.debug("Meter loop tick error: %s", exc)

            await asyncio.sleep(METER_INTERVAL_S)

    async def _heartbeat_loop(self) -> None:
        while self._running:
            try:
                await asyncio.sleep(HEARTBEAT_INTERVAL_S)
                if not self._bypass_lock.locked():
                    self.send_state_sync()
            except asyncio.CancelledError:
                break
            except Exception as exc:
                logger.debug("Heartbeat loop error: %s", exc)
