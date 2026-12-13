#!/usr/bin/env python3
"""Electrical Rules Check (ERC) & BOM verifier for migry v6.0 KiCad netlists.

Pure Python 3 standard-library verification script validating:
  - board1_analog/board1_netlist.json & board1_analog/bom_jlcpcb.csv
  - board2_digital/board2_netlist.json & board2_digital/bom_jlcpcb.csv
"""

from __future__ import annotations

import csv
import json
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any


KICAD_DIR = Path(__file__).resolve().parent
BOARD1_NETLIST = KICAD_DIR / "board1_analog" / "board1_netlist.json"
BOARD1_BOM = KICAD_DIR / "board1_analog" / "bom_jlcpcb.csv"
BOARD2_NETLIST = KICAD_DIR / "board2_digital" / "board2_netlist.json"
BOARD2_BOM = KICAD_DIR / "board2_digital" / "bom_jlcpcb.csv"

EXPECTED_BOM_HEADER = [
    "Comment",
    "Designator",
    "Footprint",
    "LCSC_or_Source",
    "Notes",
]

EXPECTED_J_PWR = {
    "1": "5V_D",
    "2": "5V_D",
    "3": "PGND",
    "4": "PGND",
}

EXPECTED_J_SIG = {
    "1": "I2S_BCK",
    "2": "DGND",
    "3": "I2S_LRCK",
    "4": "DGND",
    "5": "I2S_DIN1",
    "6": "DGND",
    "7": "I2S_DIN2",
    "8": "DGND",
    "9": "I2S_DOUT",
    "10": "DGND",
    "11": "CTRL_RELAY",
    "12": "CTRL_XSMT",
    "13": "CTRL_PAD1",
    "14": "CTRL_PAD2",
    "15": "CTRL_PAD3",
    "16": "DGND",
}

J_SIG_DGND_PINS = ("2", "4", "6", "8", "10", "16")
I2S_INTERFACE_NETS = ("I2S_BCK", "I2S_LRCK", "I2S_DIN1", "I2S_DIN2", "I2S_DOUT")


class ERCReport:
    def __init__(self) -> None:
        self.passed: list[str] = []
        self.errors: list[str] = []

    def check(self, condition: bool, pass_msg: str, fail_msg: str) -> None:
        if condition:
            self.passed.append(pass_msg)
        else:
            self.errors.append(fail_msg)

    def fail(self, msg: str) -> None:
        self.errors.append(msg)


def load_json(path: Path) -> dict[str, Any]:
    with path.open("r", encoding="utf-8") as fh:
        return json.load(fh)


def index_components(netlist: dict[str, Any]) -> dict[str, dict[str, Any]]:
    return {comp["designator"]: comp for comp in netlist["components"]}


def build_net_map(netlist: dict[str, Any]) -> dict[str, list[tuple[str, str, dict[str, Any]]]]:
    net_map: dict[str, list[tuple[str, str, dict[str, Any]]]] = defaultdict(list)
    for comp in netlist["components"]:
        des = comp["designator"]
        for pin_num, pin_info in comp["pins"].items():
            net = pin_info["net"]
            if net != "NC":
                net_map[net].append((des, pin_num, pin_info))
    return dict(net_map)


def verify_board_connectivity(
    board_name: str,
    netlist: dict[str, Any],
    report: ERCReport,
) -> dict[str, list[tuple[str, str, dict[str, Any]]]]:
    declared_nets = set(netlist.get("nets", {}).keys())
    net_map = build_net_map(netlist)
    used_nets = set(net_map.keys())

    undeclared = sorted(used_nets - declared_nets)
    unused = sorted(declared_nets - used_nets)
    report.check(
        not undeclared,
        f"[{board_name}] All pin nets are declared in nets table ({len(used_nets)} nets)",
        f"[{board_name}] Undeclared pin nets found: {undeclared}",
    )
    report.check(
        not unused,
        f"[{board_name}] Zero unused declared nets",
        f"[{board_name}] Unused declared nets found: {unused}",
    )

    floating = sorted(net for net, pins in net_map.items() if len(pins) < 2)
    report.check(
        not floating,
        f"[{board_name}] Zero unintended single-pin floating nets",
        f"[{board_name}] Single-pin floating nets detected: {floating}",
    )

    # Check duplicate component designators
    designators = [c["designator"] for c in netlist["components"]]
    dups = sorted({d for d in designators if designators.count(d) > 1})
    report.check(
        not dups,
        f"[{board_name}] All {len(designators)} component designators are unique",
        f"[{board_name}] Duplicate component designators: {dups}",
    )
    return net_map


def verify_connector_parity(
    b1_comps: dict[str, dict[str, Any]],
    b2_comps: dict[str, dict[str, Any]],
    report: ERCReport,
) -> None:
    # J_PWR 4P parity
    b1_jpwr = {p: info["net"] for p, info in b1_comps["J_PWR"]["pins"].items()}
    b2_jpwr = {p: info["net"] for p, info in b2_comps["J_PWR"]["pins"].items()}
    report.check(
        b1_jpwr == EXPECTED_J_PWR and b2_jpwr == EXPECTED_J_PWR,
        "J_PWR (4P JST-XH) 1:1 pin-to-net parity verified (5V_D x2, PGND x2)",
        f"J_PWR mismatch: B1={b1_jpwr}, B2={b2_jpwr}, expected={EXPECTED_J_PWR}",
    )

    # J_SIG 16P parity + DGND pins 2,4,6,8,10,16
    b1_jsig = {p: info["net"] for p, info in b1_comps["J_SIG"]["pins"].items()}
    b2_jsig = {p: info["net"] for p, info in b2_comps["J_SIG"]["pins"].items()}
    report.check(
        b1_jsig == EXPECTED_J_SIG and b2_jsig == EXPECTED_J_SIG,
        "J_SIG (2x8=16P box header) 1:1 pin-to-net parity verified across Board 1 & Board 2",
        f"J_SIG mismatch: B1={b1_jsig}, B2={b2_jsig}",
    )
    dgnd_ok = all(
        b1_jsig.get(p) == "DGND" and b2_jsig.get(p) == "DGND"
        for p in J_SIG_DGND_PINS
    )
    report.check(
        dgnd_ok,
        f"J_SIG DGND shield pins verified on Pins {','.join(J_SIG_DGND_PINS)}",
        f"J_SIG DGND shield pin mismatch on Pins {J_SIG_DGND_PINS}",
    )


def verify_audit_invariants(
    b1: dict[str, Any],
    b2: dict[str, Any],
    b1_comps: dict[str, dict[str, Any]],
    b2_comps: dict[str, dict[str, Any]],
    b1_nets: dict[str, list[tuple[str, str, dict[str, Any]]]],
    b2_nets: dict[str, list[tuple[str, str, dict[str, Any]]]],
    report: ERCReport,
) -> None:
    # Audit Invariant 1: PCM1808 #1 Master (MD0=H, MD1=H, FMT=L), #2 Slave (MD0=L, MD1=L, FMT=L, VINR=VREF_2V5)
    u1 = b1_comps["U1"]["pins"]
    u2 = b1_comps["U2"]["pins"]
    u1_ok = (
        u1["10"]["net"] == "3V3_A"
        and u1["11"]["net"] == "3V3_A"
        and u1["12"]["net"] == "DGND"
        and u1["6"]["net"] == "MCLK_U1"
    )
    u2_ok = (
        u2["10"]["net"] == "DGND"
        and u2["11"]["net"] == "DGND"
        and u2["12"]["net"] == "DGND"
        and u2["6"]["net"] == "MCLK_U2"
        and u2["14"]["net"] == "VREF_2V5"
    )
    mclk_not_on_jsig = not any(
        "MCLK" in pin["net"] for pin in b1_comps["J_SIG"]["pins"].values()
    )
    report.check(
        u1_ok and u2_ok and mclk_not_on_jsig,
        "Audit #1 PASS: PCM1808 #1 (256fs Master MD0=H,MD1=H,FMT=L), #2 (Slave, VINR=VREF_2V5), 12.288MHz local to Board 1",
        f"Audit #1 FAIL: U1_ok={u1_ok}, U2_ok={u2_ok}, mclk_not_on_jsig={mclk_not_on_jsig}",
    )

    # Audit Invariant 2: PCM5102A SCK=DGND, XSMT 2.2k series + 10k PD, NO capacitor on XSMT
    u3 = b1_comps["U3"]["pins"]
    xsmt_net = u3["17"]["net"]
    xsmt_attached = b1_nets.get(xsmt_net, [])
    xsmt_caps = [
        des for des, _, _ in xsmt_attached
        if b1_comps[des]["category"] == "Capacitor"
    ]
    ctrl_xsmt_caps = [
        des for des, _, _ in b1_nets.get("CTRL_XSMT", [])
        if b1_comps[des]["category"] == "Capacitor"
    ]
    has_2k2 = (
        b1_comps.get("R_XSMT_SER", {}).get("value") == "2.2k"
        and {p["net"] for p in b1_comps["R_XSMT_SER"]["pins"].values()} == {"CTRL_XSMT", xsmt_net}
    )
    has_10k_pd = (
        b1_comps.get("R_XSMT_PD", {}).get("value") == "10k"
        and {p["net"] for p in b1_comps["R_XSMT_PD"]["pins"].values()} == {xsmt_net, "DGND"}
    )
    report.check(
        u3["12"]["net"] == "DGND" and has_2k2 and has_10k_pd and not xsmt_caps and not ctrl_xsmt_caps,
        "Audit #2 PASS: PCM5102A SCK=DGND, XSMT has 2.2k series + 10k PD, zero capacitor on XSMT",
        f"Audit #2 FAIL: SCK={u3['12']['net']}, 2.2k={has_2k2}, 10k_PD={has_10k_pd}, xsmt_caps={xsmt_caps + ctrl_xsmt_caps}",
    )

    # Audit Invariant 3: J_SIG back-power guard on all 5 I2S lines
    direct_codec_violations = []
    unguarded_lines = []
    for net in I2S_INTERFACE_NETS:
        attached_des = {des for des, _, _ in b1_nets.get(net, [])}
        if attached_des & {"U1", "U2", "U3"}:
            direct_codec_violations.append((net, sorted(attached_des & {"U1", "U2", "U3"})))
        guards = [
            des for des in attached_des
            if b1_comps[des]["category"] == "BackPowerGuard"
        ]
        if not guards:
            unguarded_lines.append(net)
    report.check(
        not direct_codec_violations and not unguarded_lines,
        "Audit #3 PASS: All 5 J_SIG I2S lines isolated by BackPowerGuard (150R / SN74AXC4T774)",
        f"Audit #3 FAIL: direct_codec={direct_codec_violations}, unguarded={unguarded_lines}",
    )

    # Audit Invariant 4: MCP23017 Rev.D errata (GPA7 & GPB7 outputs only, addr 0x20)
    u202 = b2_comps["U202"]["pins"]
    addr_0x20 = all(u202[p]["net"] == "DGND" for p in ("15", "16", "17"))
    gpa7_out = u202["28"]["type"] == "output" and u202["28"]["net"] == "CTRL_PAD1"
    gpb7_out = u202["8"]["type"] == "output" and u202["8"]["net"] == "NC"
    report.check(
        addr_0x20 and gpa7_out and gpb7_out,
        "Audit #4 PASS: MCP23017 (0x20) Rev.D safe (GPA7=output CTRL_PAD1, GPB7=unused output)",
        f"Audit #4 FAIL: addr_0x20={addr_0x20}, GPA7={u202['28']}, GPB7={u202['8']}",
    )

    # Power & safety invariants
    # 1) 3V3_D has exactly one power source (U201:3V3)
    v33d_sources = [
        f"{des}:{pin}"
        for des, pin, info in b2_nets.get("3V3_D", [])
        if info["type"] == "power_out"
    ]
    report.check(
        v33d_sources == ["U201:3V3"],
        "Power PASS: 3V3_D has single power source (U201:3V3 RP2040-Zero internal LDO)",
        f"Power FAIL: 3V3_D sources={v33d_sources} (expected strictly ['U201:3V3'])",
    )

    # 2) Analog/Digital power rail separation across boards
    b1_all_nets = set(b1_nets.keys())
    b2_all_nets = set(b2_nets.keys())
    analog_only_on_b2 = b2_all_nets & {"9V_A", "5V_A", "3V3_A", "AGND", "VREF_2V5", "VREF_4V5"}
    digital_3v3_on_b1 = b1_all_nets & {"3V3_D"}
    report.check(
        not analog_only_on_b2 and not digital_3v3_on_b1,
        "Power PASS: Analog rails (9V_A/5V_A/3V3_A/AGND) isolated to Board 1; 3V3_D isolated to Board 2",
        f"Power FAIL: analog_on_b2={sorted(analog_only_on_b2)}, 3V3_D_on_b1={sorted(digital_3v3_on_b1)}",
    )

    # 3) MCP6022-I/P 5.5V max enforcement (must be 5V_A)
    mcp_ok = (
        b1_comps["U4"]["pins"]["8"]["net"] == "5V_A"
        and b1_comps["U5"]["pins"]["8"]["net"] == "5V_A"
    )
    report.check(
        mcp_ok,
        "Safety PASS: U4 & U5 (MCP6022-I/P) strictly powered from 5V_A (<= 5.5V limit)",
        f"Safety FAIL: U4 VDD={b1_comps['U4']['pins']['8']['net']}, U5 VDD={b1_comps['U5']['pins']['8']['net']}",
    )

    # 4) TA4805S pinout (1:IN, 2:OUT, 3:GND) + >=33uF electrolytic on 5V_A
    ta = b1_comps["U_REG5A"]["pins"]
    ta_pinout_ok = (
        ta["1"]["name"] == "IN" and ta["1"]["net"] == "V_BUS_9V"
        and ta["2"]["name"] == "OUT" and ta["2"]["net"] == "5V_A"
        and ta["3"]["name"] == "GND" and ta["3"]["net"] == "AGND"
    )
    ta_cap_ok = any(
        b1_comps[des].get("attributes", {}).get("dielectric") == "electrolytic"
        and b1_comps[des].get("attributes", {}).get("capacitance_uf", 0) >= 33
        for des, _, _ in b1_nets.get("5V_A", [])
    )
    report.check(
        ta_pinout_ok and ta_cap_ok,
        "Safety PASS: TA4805S pinout (1:IN, 2:OUT, 3:GND) and >=33uF electrolytic verified",
        f"Safety FAIL: ta_pinout_ok={ta_pinout_ok}, ta_cap_ok={ta_cap_ok}",
    )

    # 5) NJM2845DL1-33 pinout (1:VIN, 2:GND, 3:VOUT)
    njm = b1_comps["U_REG33A"]["pins"]
    njm_ok = (
        njm["1"]["name"] == "VIN" and njm["1"]["net"] == "5V_A"
        and njm["2"]["name"] == "GND" and njm["2"]["net"] == "AGND"
        and njm["3"]["name"] == "VOUT" and njm["3"]["net"] == "3V3_A"
    )
    report.check(
        njm_ok,
        "Safety PASS: NJM2845DL1-33 pinout (1:VIN, 2:GND, 3:VOUT) verified",
        f"Safety FAIL: NJM2845DL1-33 pins={njm}",
    )

    # 6) Relay 941H-2C-5D coil on 5V_D / PGND (never 5V_A / AGND)
    relay_ok = (
        b1_comps["K1"]["pins"]["1"]["net"] == "5V_D"
        and b1_comps["Q1"]["pins"]["1"]["net"] == "PGND"
    )
    report.check(
        relay_ok,
        "Safety PASS: K1 (941H-2C-5D) coil powered by 5V_D and Q1 emitter returns to PGND",
        f"Safety FAIL: K1 COIL+={b1_comps['K1']['pins']['1']['net']}, Q1 E={b1_comps['Q1']['pins']['1']['net']}",
    )

    # 7) RP2040-Zero no bottom SMD pins (GP16-25) used
    u201_pins = set(b2_comps["U201"]["pins"].keys())
    forbidden_smd = {f"GP{i}" for i in range(16, 26)}
    used_smd = sorted(u201_pins & forbidden_smd)
    report.check(
        not used_smd and b2_comps["U201"].get("attributes", {}).get("bottom_smd_pins_used") is False,
        "Board 2 PASS: RP2040-Zero uses side/edge pins only (zero bottom SMD GP16-25 pins)",
        f"Board 2 FAIL: forbidden bottom SMD pins present: {used_smd}",
    )


def verify_bom_csv(
    board_name: str,
    bom_path: Path,
    netlist_comps: dict[str, dict[str, Any]],
    report: ERCReport,
) -> None:
    with bom_path.open("r", encoding="utf-8", newline="") as fh:
        reader = csv.DictReader(fh)
        report.check(
            reader.fieldnames == EXPECTED_BOM_HEADER,
            f"[{board_name} BOM] Header matches JLCPCB format ({','.join(EXPECTED_BOM_HEADER)})",
            f"[{board_name} BOM] Unexpected header: {reader.fieldnames}",
        )
        bom_designators: dict[str, dict[str, str]] = {}
        row_count = 0
        bad_rows = []
        dup_designators = []
        for idx, row in enumerate(reader, start=2):
            row_count += 1
            comment = (row.get("Comment") or "").strip()
            designator_field = (row.get("Designator") or "").strip()
            footprint = (row.get("Footprint") or "").strip()
            source = (row.get("LCSC_or_Source") or "").strip()
            if not (comment and designator_field and footprint and source):
                bad_rows.append(idx)
                continue
            for des in [d.strip() for d in designator_field.split(",") if d.strip()]:
                if des in bom_designators:
                    dup_designators.append(des)
                bom_designators[des] = {
                    "Comment": comment,
                    "Footprint": footprint,
                }

    report.check(
        row_count > 0 and not bad_rows,
        f"[{board_name} BOM] Parsed {row_count} rows cleanly ({len(bom_designators)} designators)",
        f"[{board_name} BOM] Empty/malformed rows at CSV lines: {bad_rows}",
    )
    report.check(
        not dup_designators,
        f"[{board_name} BOM] Zero duplicate designators in BOM",
        f"[{board_name} BOM] Duplicate designators in BOM: {sorted(set(dup_designators))}",
    )

    net_set = set(netlist_comps.keys())
    bom_set = set(bom_designators.keys())
    missing_from_bom = sorted(net_set - bom_set)
    extra_in_bom = sorted(bom_set - net_set)
    report.check(
        not missing_from_bom and not extra_in_bom,
        f"[{board_name} BOM] 1:1 designator match with netlist ({len(net_set)} components)",
        f"[{board_name} BOM] Designator mismatch: missing_from_bom={missing_from_bom}, extra_in_bom={extra_in_bom}",
    )

    fp_mismatches = []
    for des in sorted(net_set & bom_set):
        if netlist_comps[des]["footprint"] != bom_designators[des]["Footprint"]:
            fp_mismatches.append(
                f"{des}: netlist={netlist_comps[des]['footprint']} vs bom={bom_designators[des]['Footprint']}"
            )
    report.check(
        not fp_mismatches,
        f"[{board_name} BOM] 100% footprint parity between netlist and BOM",
        f"[{board_name} BOM] Footprint mismatches: {fp_mismatches}",
    )


def main() -> int:
    report = ERCReport()
    for path in (BOARD1_NETLIST, BOARD1_BOM, BOARD2_NETLIST, BOARD2_BOM):
        if not path.is_file():
            print(f"[FATAL] Missing required file: {path}", file=sys.stderr)
            return 2

    b1 = load_json(BOARD1_NETLIST)
    b2 = load_json(BOARD2_NETLIST)
    b1_comps = index_components(b1)
    b2_comps = index_components(b2)

    b1_nets = verify_board_connectivity("board1_analog", b1, report)
    b2_nets = verify_board_connectivity("board2_digital", b2, report)
    verify_connector_parity(b1_comps, b2_comps, report)
    verify_audit_invariants(b1, b2, b1_comps, b2_comps, b1_nets, b2_nets, report)
    verify_bom_csv("board1_analog", BOARD1_BOM, b1_comps, report)
    verify_bom_csv("board2_digital", BOARD2_BOM, b2_comps, report)

    print("=" * 72)
    print("migry v6.0 PCB Netlist & JLCPCB BOM Electrical Rules Check (ERC)")
    print("=" * 72)
    for msg in report.passed:
        print(f"  [PASS] {msg}")
    for msg in report.errors:
        print(f"  [FAIL] {msg}")
    print("-" * 72)
    total = len(report.passed) + len(report.errors)
    print(f"Summary: {len(report.passed)}/{total} checks passed, {len(report.errors)} failed.")
    if report.errors:
        print("RESULT: FAIL")
        return 1
    print("RESULT: 100% PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
