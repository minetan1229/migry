#!/usr/bin/env python3
"""
migry v6.0 — 無線3段スライドスイッチ連動 rfkill & Wi-Fi AP 制御デーモン

GPIO17 (BLE接点) / GPIO27 (Wi-Fi接点) を内部プルアップで読み取り、
50ms デバウンス後に無線状態を即座に反映する。

状態表 (内部プルアップ、スイッチONでGND=L):
  GPIO17=H, GPIO27=H -> OFF  : AP停止 -> rfkill block all
  GPIO17=L, GPIO27=H -> BLE  : AP停止 -> rfkill block wifi + rfkill unblock bluetooth (Phase 3予約)
  GPIO17=H, GPIO27=L -> WIFI : rfkill block bluetooth + rfkill unblock wifi -> nmcli con up migry-ap
  GPIO17=L, GPIO27=L -> FAULT: 異常入力として警告ログを出力し安全側 (OFF) にフォールバック

※ GPIO ピン番号は --gpio-ble / --gpio-wifi（または環境変数 MIGRY_GPIO_BLE / MIGRY_GPIO_WIFI）で変更可能。
"""

from __future__ import annotations

import argparse
import logging
import os
import shutil
import signal
import subprocess
import sys
import time
from typing import Optional, Tuple

MODE_OFF = "off"
MODE_BLE = "ble"
MODE_WIFI = "wifi"
VALID_MODES = (MODE_OFF, MODE_BLE, MODE_WIFI)

LOG = logging.getLogger("migry-wireless-sw")


class GpioReader:
    """gpiod (v2 / v1 Python bindings) または gpioget CLI で 2 ピンを内部プルアップ読み取りする。"""

    def __init__(self, chip: str, gpio_ble: int, gpio_wifi: int) -> None:
        self.chip = chip
        self.gpio_ble = gpio_ble
        self.gpio_wifi = gpio_wifi
        self._backend = "none"
        self._req = None
        self._chip_obj = None
        self._lines_v1 = None
        self._init_backend()

    def _init_backend(self) -> None:
        # 1. Python gpiod (v2 API or v1 API) を優先
        try:
            import gpiod  # type: ignore

            # libgpiod v2 API 判定
            if hasattr(gpiod, "request_lines") and hasattr(gpiod, "LineSettings"):
                from gpiod.line import Bias, Direction  # type: ignore

                chip_path = self.chip if self.chip.startswith("/dev/") else f"/dev/{self.chip}"
                settings = gpiod.LineSettings(
                    direction=Direction.INPUT,
                    bias=Bias.PULL_UP,
                )
                self._req = gpiod.request_lines(
                    chip_path,
                    consumer="migry-wireless-sw",
                    config={
                        self.gpio_ble: settings,
                        self.gpio_wifi: settings,
                    },
                )
                self._backend = "gpiod_v2"
                LOG.info("GPIO backend: python gpiod v2 (%s, BLE=%d, WIFI=%d)", chip_path, self.gpio_ble, self.gpio_wifi)
                return

            # libgpiod v1 API
            if hasattr(gpiod, "Chip"):
                chip_obj = gpiod.Chip(self.chip)
                lines = chip_obj.get_lines([self.gpio_ble, self.gpio_wifi])
                flags = getattr(gpiod, "LINE_REQ_FLAG_BIAS_PULL_UP", 0)
                lines.request(
                    consumer="migry-wireless-sw",
                    type=gpiod.LINE_REQ_DIR_IN,
                    flags=flags,
                )
                self._chip_obj = chip_obj
                self._lines_v1 = lines
                self._backend = "gpiod_v1"
                LOG.info("GPIO backend: python gpiod v1 (%s, BLE=%d, WIFI=%d)", self.chip, self.gpio_ble, self.gpio_wifi)
                return
        except Exception as exc:
            LOG.debug("python gpiod 初期化をスキップ (%s); gpioget CLI へフォールバック", exc)

        # 2. gpioget CLI フォールバック
        if shutil.which("gpioget"):
            self._backend = "gpioget_cli"
            LOG.info("GPIO backend: gpioget CLI (%s, BLE=%d, WIFI=%d)", self.chip, self.gpio_ble, self.gpio_wifi)
            return

        raise RuntimeError(
            "GPIO 読み取り手段が見つかりません。python3-libgpiod または gpiod (gpioget) をインストールしてください。"
        )

    def read_pins(self) -> Tuple[int, int]:
        """(ble_pin_level, wifi_pin_level) を 0(L) または 1(H) で返す。"""
        if self._backend == "gpiod_v2":
            vals = self._req.get_values([self.gpio_ble, self.gpio_wifi])
            return (1 if int(vals[0].value) else 0, 1 if int(vals[1].value) else 0)

        if self._backend == "gpiod_v1":
            vals = self._lines_v1.get_values()
            return (1 if int(vals[0]) else 0, 1 if int(vals[1]) else 0)

        if self._backend == "gpioget_cli":
            return self._read_gpioget_cli()

        raise RuntimeError(f"未初期化の GPIO バックエンド: {self._backend}")

    def _read_gpioget_cli(self) -> Tuple[int, int]:
        # libgpiod v1 構文をまず試行、失敗時に v2 構文へフォールバック
        cmds = [
            ["gpioget", "--bias=pull-up", self.chip, str(self.gpio_ble), str(self.gpio_wifi)],
            ["gpioget", "--chip", self.chip, "--bias", "pull-up", "--numeric", str(self.gpio_ble), str(self.gpio_wifi)],
        ]
        last_err = ""
        for cmd in cmds:
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            if res.returncode == 0:
                tokens = res.stdout.strip().split()
                parsed = []
                for tok in tokens:
                    if tok in ("0", "1"):
                        parsed.append(int(tok))
                    elif "=" in tok:
                        rhs = tok.split("=", 1)[1]
                        if rhs in ("0", "1"):
                            parsed.append(int(rhs))
                        elif rhs == "active":
                            parsed.append(1)
                        elif rhs == "inactive":
                            parsed.append(0)
                if len(parsed) == 2:
                    return (parsed[0], parsed[1])
            last_err = res.stderr.strip() or res.stdout.strip()
        raise RuntimeError(f"gpioget 読み取りに失敗しました: {last_err}")

    def close(self) -> None:
        try:
            if self._req is not None:
                self._req.release()
            if self._lines_v1 is not None:
                self._lines_v1.release()
            if self._chip_obj is not None:
                self._chip_obj.close()
        except Exception:
            pass


def decode_switch_mode(ble_level: int, wifi_level: int) -> str:
    """プルアップ前提の2接点レベルから無線モードを判定する。"""
    if ble_level == 1 and wifi_level == 1:
        return MODE_OFF
    if ble_level == 0 and wifi_level == 1:
        return MODE_BLE
    if ble_level == 1 and wifi_level == 0:
        return MODE_WIFI
    LOG.warning("異常なスイッチ入力を検出 (BLE=L, WIFI=L)。安全側 OFF へフォールバックします。")
    return MODE_OFF


def run_cmd(cmd: list[str], dry_run: bool, ignore_error: bool = False) -> bool:
    cmd_str = " ".join(cmd)
    if dry_run:
        LOG.info("[DRY-RUN] %s", cmd_str)
        return True

    if shutil.which(cmd[0]) is None:
        if ignore_error:
            LOG.debug("コマンド未検出のためスキップ: %s", cmd[0])
            return False
        LOG.error("コマンドが見つかりません: %s", cmd[0])
        return False

    res = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if res.returncode != 0:
        msg = res.stderr.strip() or res.stdout.strip()
        if ignore_error:
            LOG.debug("コマンド終了コード %d (無視): %s (%s)", res.returncode, cmd_str, msg)
        else:
            LOG.warning("コマンド失敗 (rc=%d): %s (%s)", res.returncode, cmd_str, msg)
        return False
    LOG.debug("実行完了: %s", cmd_str)
    return True


def stop_ap(ap_con: str, dry_run: bool) -> None:
    if dry_run or shutil.which("nmcli") is not None:
        run_cmd(["nmcli", "con", "down", ap_con], dry_run=dry_run, ignore_error=True)
    else:
        run_cmd(["systemctl", "stop", "hostapd", "dnsmasq"], dry_run=dry_run, ignore_error=True)


def _wait_wlan_ready(timeout_sec: float = 5.0, interval_sec: float = 0.5) -> bool:
    """rfkill unblock 後に NetworkManager の wlan0 が利用可能になるまで待機する。"""
    if shutil.which("nmcli") is None:
        time.sleep(1.0)
        return True
    deadline = time.monotonic() + timeout_sec
    while time.monotonic() < deadline:
        res = subprocess.run(
            ["nmcli", "-t", "-f", "DEVICE,STATE", "dev"],
            capture_output=True,
            text=True,
            check=False,
        )
        if res.returncode == 0:
            for line in res.stdout.splitlines():
                if line.startswith("wlan0:"):
                    state = line.split(":", 1)[1].strip().lower()
                    if state not in ("unavailable", "unmanaged"):
                        return True
        time.sleep(interval_sec)
    return False


def start_ap(ap_con: str, dry_run: bool, max_retries: int = 5, retry_delay_sec: float = 0.5) -> bool:
    if dry_run:
        return run_cmd(["nmcli", "con", "up", ap_con], dry_run=True, ignore_error=False)

    if shutil.which("nmcli") is not None:
        _wait_wlan_ready(timeout_sec=5.0, interval_sec=0.5)
        for attempt in range(1, max_retries + 1):
            if run_cmd(["nmcli", "con", "up", ap_con], dry_run=False, ignore_error=(attempt < max_retries)):
                return True
            if attempt < max_retries:
                LOG.info("Wi-Fi AP 起動をリトライします (%d/%d)...", attempt, max_retries)
                time.sleep(retry_delay_sec)
        LOG.error("Wi-Fi AP '%s' の起動に失敗しました (最大リトライ回数到達)", ap_con)
        return False

    # hostapd + dnsmasq フォールバック
    run_cmd(["ip", "addr", "replace", "192.168.4.1/24", "dev", "wlan0"], dry_run=False, ignore_error=True)
    run_cmd(["ip", "link", "set", "wlan0", "up"], dry_run=False, ignore_error=True)
    return run_cmd(["systemctl", "start", "dnsmasq", "hostapd"], dry_run=False, ignore_error=False)


def apply_wireless_mode(mode: str, ap_con: str, dry_run: bool) -> bool:
    LOG.info("無線モードを適用します: %s", mode.upper())
    if mode == MODE_OFF:
        stop_ap(ap_con, dry_run=dry_run)
        return run_cmd(["rfkill", "block", "all"], dry_run=dry_run)
    elif mode == MODE_BLE:
        stop_ap(ap_con, dry_run=dry_run)
        ok_wifi = run_cmd(["rfkill", "block", "wifi"], dry_run=dry_run)
        ok_bt = run_cmd(["rfkill", "unblock", "bluetooth"], dry_run=dry_run)
        return ok_wifi and ok_bt
    elif mode == MODE_WIFI:
        run_cmd(["rfkill", "block", "bluetooth"], dry_run=dry_run)
        ok_wifi = run_cmd(["rfkill", "unblock", "wifi"], dry_run=dry_run)
        ok_ap = start_ap(ap_con, dry_run=dry_run)
        return ok_wifi and ok_ap
    else:
        raise ValueError(f"不正なモード: {mode}")


def read_debounced_mode(reader: GpioReader, debounce_ms: int) -> str:
    """50ms デバウンス（連続2回一致）で安定したスイッチモードを取得する。"""
    sample1 = decode_switch_mode(*reader.read_pins())
    if debounce_ms <= 0:
        return sample1
    time.sleep(debounce_ms / 1000.0)
    sample2 = decode_switch_mode(*reader.read_pins())
    if sample1 == sample2:
        return sample2
    # 遷移中だった場合はもう1回待って確定させる
    time.sleep(debounce_ms / 1000.0)
    return decode_switch_mode(*reader.read_pins())


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="migry v6.0 無線3段スライドスイッチ連動 rfkill / Wi-Fi AP デーモン"
    )
    parser.add_argument("--chip", default=os.environ.get("MIGRY_GPIO_CHIP", "gpiochip0"), help="GPIO チップ名 (既定: gpiochip0)")
    parser.add_argument("--gpio-ble", type=int, default=int(os.environ.get("MIGRY_GPIO_BLE", "17")), help="BLE 接点 BCM ピン番号 (既定: 17)")
    parser.add_argument("--gpio-wifi", type=int, default=int(os.environ.get("MIGRY_GPIO_WIFI", "27")), help="Wi-Fi 接点 BCM ピン番号 (既定: 27)")
    parser.add_argument("--ap-con", default=os.environ.get("MIGRY_AP_CON", "migry-ap"), help="NetworkManager AP プロファイル名 (既定: migry-ap)")
    parser.add_argument("--debounce-ms", type=int, default=50, help="デバウンス時間 ms (既定: 50)")
    parser.add_argument("--poll-ms", type=int, default=200, help="ポーリング周期 ms (既定: 200)")
    parser.add_argument("--once", action="store_true", help="現在位置を1回だけ反映して終了")
    parser.add_argument("--simulate", choices=VALID_MODES, default=None, help="GPIOを読まず指定モードを模擬適用して終了 (off|ble|wifi)")
    parser.add_argument("--dry-run", action="store_true", help="rfkill / nmcli コマンドを実行せずログ出力のみ行う")
    parser.add_argument("--verbose", action="store_true", help="デバッグログを有効化")
    return parser.parse_args(argv)


def main(argv: Optional[list[str]] = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)

    logging.basicConfig(
        level=logging.DEBUG if args.verbose else logging.INFO,
        format="%(levelname)s [%(name)s] %(message)s",
        stream=sys.stdout,
    )

    if args.simulate is not None:
        LOG.info("シミュレーションモード: %s (dry_run=%s)", args.simulate.upper(), args.dry_run)
        apply_wireless_mode(args.simulate, ap_con=args.ap_con, dry_run=args.dry_run)
        return 0

    stop_requested = False

    def _handle_signal(signum: int, _frame: object) -> None:
        nonlocal stop_requested
        LOG.info("シグナル %d を受信したため終了します", signum)
        stop_requested = True

    signal.signal(signal.SIGTERM, _handle_signal)
    signal.signal(signal.SIGINT, _handle_signal)

    reader = GpioReader(chip=args.chip, gpio_ble=args.gpio_ble, gpio_wifi=args.gpio_wifi)
    try:
        target_mode = read_debounced_mode(reader, debounce_ms=args.debounce_ms)
        LOG.info("起動時のスイッチ位置を検出: %s", target_mode.upper())
        applied = apply_wireless_mode(target_mode, ap_con=args.ap_con, dry_run=args.dry_run)
        current_mode: Optional[str] = target_mode if applied else None

        if args.once:
            return 0 if applied else 1

        poll_sec = max(0.05, args.poll_ms / 1000.0)
        while not stop_requested:
            time.sleep(poll_sec)
            if stop_requested:
                break
            raw_mode = decode_switch_mode(*reader.read_pins())
            if raw_mode != current_mode:
                stable_mode = read_debounced_mode(reader, debounce_ms=args.debounce_ms)
                if stable_mode != current_mode:
                    if current_mode is None:
                        LOG.info("無線モード適用を再試行します: %s", stable_mode.upper())
                    else:
                        LOG.info("スイッチ切替を検出: %s -> %s", current_mode.upper(), stable_mode.upper())
                    if apply_wireless_mode(stable_mode, ap_con=args.ap_con, dry_run=args.dry_run):
                        current_mode = stable_mode
    finally:
        reader.close()

    return 0


if __name__ == "__main__":
    sys.exit(main())
