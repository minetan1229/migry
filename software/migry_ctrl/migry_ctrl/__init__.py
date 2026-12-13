"""migry v6.0 Raspberry Pi 4B Control Daemon (migry-ctrl).

Single Source of Truth control plane bridging Web UI (HTTP/WS),
RP2040-Zero coprocessor (UART0 COBS/CRC8), and migry-dsp (POSIX SHM + UDS).
Uses Python 3 standard library only.
"""

__version__ = "6.0.0"

__all__ = ["__version__"]
