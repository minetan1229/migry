"""Pure-stdlib asyncio HTTP/1.1 + RFC 6455 WebSocket server for migry-ctrl.

Authoritative specification: docs/PROTOCOL.md (Section 2).
- Static PWA file serving with MIME types and path-traversal protection
- REST API: GET /api/health, GET /api/presets, POST /api/presets/:id/save,
            POST /api/files/nam, POST /api/files/ir
- WebSocket: WS /ws (RFC 6455)

Uses Python 3 standard library only (asyncio, hashlib, base64, struct, json, urllib.parse, pathlib, re).
"""

from __future__ import annotations

import asyncio
import base64
import hashlib
import json
import logging
from pathlib import Path
import re
import struct
from typing import Any, Awaitable, Callable, Optional, TYPE_CHECKING
from urllib.parse import unquote, urlsplit

from .store import ValidationError

if TYPE_CHECKING:
    from .app import MigryControlApp

logger = logging.getLogger(__name__)

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_HTTP_HEADER_BYTES = 16 * 1024
MAX_HTTP_BODY_BYTES = 10 * 1024 * 1024  # 10 MB (accommodates 8 MB IR + multipart overhead)

MIME_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".htm": "text/html; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".js": "application/javascript; charset=utf-8",
    ".mjs": "application/javascript; charset=utf-8",
    ".json": "application/json; charset=utf-8",
    ".svg": "image/svg+xml",
    ".webmanifest": "application/manifest+json; charset=utf-8",
    ".png": "image/png",
    ".ico": "image/x-icon",
    ".txt": "text/plain; charset=utf-8",
    ".wasm": "application/wasm",
}

_PRESET_SAVE_RE = re.compile(r"^/api/presets/([^/]+)/save$")
_BOUNDARY_RE = re.compile(r'boundary=(?:"([^"]+)"|([^;\s]+))', re.IGNORECASE)
_DISPOSITION_NAME_RE = re.compile(r'name="([^"]+)"')
_DISPOSITION_FILENAME_RE = re.compile(r'filename="([^"]*)"')


def _compute_ws_accept(key: str) -> str:
    digest = hashlib.sha1((key.strip() + WS_GUID).encode("ascii")).digest()
    return base64.b64encode(digest).decode("ascii")


def _encode_ws_frame(payload: bytes, opcode: int = 0x1) -> bytes:
    """Encode a server-to-client (unmasked) RFC 6455 frame."""
    header = bytearray()
    header.append(0x80 | (opcode & 0x0F))
    length = len(payload)
    if length < 126:
        header.append(length)
    elif length < 65536:
        header.append(126)
        header.extend(struct.pack("!H", length))
    else:
        header.append(127)
        header.extend(struct.pack("!Q", length))
    return bytes(header) + payload


async def _read_ws_frame(reader: asyncio.StreamReader) -> tuple[int, bytes, bool]:
    """Read a single RFC 6455 frame. Returns (opcode, payload, fin)."""
    head = await reader.readexactly(2)
    b0, b1 = head[0], head[1]
    fin = bool(b0 & 0x80)
    opcode = b0 & 0x0F
    masked = bool(b1 & 0x80)
    length = b1 & 0x7F

    if length == 126:
        (length,) = struct.unpack("!H", await reader.readexactly(2))
    elif length == 127:
        (length,) = struct.unpack("!Q", await reader.readexactly(8))

    if length > 1024 * 1024:
        raise ValueError("WebSocket frame too large")

    mask_key = await reader.readexactly(4) if masked else None
    payload = await reader.readexactly(length) if length > 0 else b""
    if mask_key is not None and payload:
        payload = bytes(b ^ mask_key[i & 3] for i, b in enumerate(payload))

    return opcode, payload, fin


def parse_multipart_file(content_type: str, body: bytes, field_name: str = "file") -> tuple[str, bytes]:
    """Pure-stdlib multipart/form-data parser extracting (filename, file_bytes) for `field_name`."""
    m = _BOUNDARY_RE.search(content_type)
    if not m:
        raise ValidationError("INVALID_MULTIPART", "Missing multipart boundary in Content-Type")
    boundary = (m.group(1) or m.group(2)).encode("latin-1")
    delimiter = b"--" + boundary

    parts = body.split(delimiter)
    for part in parts[1:]:
        if part.startswith(b"--"):
            break
        if part.startswith(b"\r\n"):
            part = part[2:]
        elif part.startswith(b"\n"):
            part = part[1:]

        sep = b"\r\n\r\n"
        sep_idx = part.find(sep)
        if sep_idx == -1:
            sep = b"\n\n"
            sep_idx = part.find(sep)
        if sep_idx == -1:
            continue

        header_raw = part[:sep_idx].decode("latin-1", errors="replace")
        content = part[sep_idx + len(sep) :]
        if content.endswith(b"\r\n"):
            content = content[:-2]
        elif content.endswith(b"\n"):
            content = content[:-1]

        disp_line = ""
        for line in header_raw.splitlines():
            if line.lower().startswith("content-disposition:"):
                disp_line = line
                break

        name_m = _DISPOSITION_NAME_RE.search(disp_line)
        if not name_m or name_m.group(1) != field_name:
            continue
        fn_m = _DISPOSITION_FILENAME_RE.search(disp_line)
        filename = fn_m.group(1) if fn_m else ""
        return filename, content

    raise ValidationError("MISSING_FILE", f"Multipart field '{field_name}' not found")


class WebSocketClient:
    """Represents a single connected RFC 6455 WebSocket client."""

    def __init__(self, writer: asyncio.StreamWriter) -> None:
        self.writer = writer
        self._lock = asyncio.Lock()
        self.closed = False

    async def send_json(self, obj: dict[str, Any]) -> None:
        if self.closed:
            return
        raw = json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        frame = _encode_ws_frame(raw, opcode=0x1)
        async with self._lock:
            if self.closed:
                return
            self.writer.write(frame)
            await self.writer.drain()

    async def send_pong(self, payload: bytes) -> None:
        if self.closed:
            return
        frame = _encode_ws_frame(payload, opcode=0xA)
        async with self._lock:
            if self.closed:
                return
            self.writer.write(frame)
            await self.writer.drain()

    async def close(self) -> None:
        if self.closed:
            return
        self.closed = True
        try:
            self.writer.write(_encode_ws_frame(b"", opcode=0x8))
            await self.writer.drain()
        except Exception:
            pass
        try:
            self.writer.close()
        except Exception:
            pass


class MigryWebServer:
    """Single-process asyncio HTTP/1.1 + WebSocket server."""

    def __init__(
        self,
        app: "MigryControlApp",
        host: str = "0.0.0.0",
        port: int = 80,
        web_dir: str | Path = "/opt/migry/web_ui",
    ) -> None:
        self.app = app
        self.host = host
        self.port = port
        self.web_dir = Path(web_dir)
        self._server: Optional[asyncio.AbstractServer] = None
        self._ws_clients: set[WebSocketClient] = set()

    @property
    def bound_port(self) -> int:
        if self._server and self._server.sockets:
            return int(self._server.sockets[0].getsockname()[1])
        return self.port

    @property
    def client_count(self) -> int:
        return len(self._ws_clients)

    async def start(self) -> None:
        self._server = await asyncio.start_server(
            self._handle_connection,
            host=self.host,
            port=self.port,
        )
        logger.info("HTTP/WS server listening on %s:%d (web_dir=%s)", self.host, self.bound_port, self.web_dir)

    async def stop(self) -> None:
        clients = list(self._ws_clients)
        self._ws_clients.clear()
        for client in clients:
            await client.close()
        if self._server is not None:
            self._server.close()
            await self._server.wait_closed()
            self._server = None

    async def broadcast_json(self, payload: dict[str, Any]) -> None:
        if not self._ws_clients:
            return
        dead: list[WebSocketClient] = []
        for client in list(self._ws_clients):
            try:
                await client.send_json(payload)
            except Exception:
                dead.append(client)
        for client in dead:
            self._ws_clients.discard(client)
            await client.close()

    async def _send_http(
        self,
        writer: asyncio.StreamWriter,
        status_code: int,
        reason: str,
        body: bytes,
        content_type: str = "application/json; charset=utf-8",
        extra_headers: Optional[dict[str, str]] = None,
    ) -> None:
        lines = [
            f"HTTP/1.1 {status_code} {reason}",
            f"Content-Type: {content_type}",
            f"Content-Length: {len(body)}",
            "Connection: close",
            "Cache-Control: no-cache",
        ]
        if extra_headers:
            for k, v in extra_headers.items():
                lines.append(f"{k}: {v}")
        head = ("\r\n".join(lines) + "\r\n\r\n").encode("latin-1")
        writer.write(head + body)
        await writer.drain()

    async def _send_json(self, writer: asyncio.StreamWriter, status_code: int, reason: str, obj: Any) -> None:
        body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        await self._send_http(writer, status_code, reason, body)

    async def _handle_connection(
        self,
        reader: asyncio.StreamReader,
        writer: asyncio.StreamWriter,
    ) -> None:
        upgraded = False
        try:
            raw_head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), timeout=10.0)
            if len(raw_head) > MAX_HTTP_HEADER_BYTES:
                await self._send_json(writer, 431, "Request Header Fields Too Large", {"error": "Headers too large"})
                return
        except (asyncio.IncompleteReadError, asyncio.TimeoutError, asyncio.LimitOverrunError):
            writer.close()
            return
        except Exception:
            writer.close()
            return

        try:
            header_lines = raw_head.decode("latin-1").split("\r\n")
            req_line = header_lines[0].split(" ")
            if len(req_line) < 2:
                await self._send_json(writer, 400, "Bad Request", {"error": "Malformed request line"})
                return
            method = req_line[0].upper()
            raw_target = req_line[1]
            parsed_url = urlsplit(raw_target)
            path = parsed_url.path

            headers: dict[str, str] = {}
            for line in header_lines[1:]:
                if ":" in line:
                    k, v = line.split(":", 1)
                    headers[k.strip().lower()] = v.strip()

            # WebSocket upgrade check
            if path == "/ws" and headers.get("upgrade", "").lower() == "websocket":
                ws_key = headers.get("sec-websocket-key")
                if not ws_key:
                    await self._send_json(writer, 400, "Bad Request", {"error": "Missing Sec-WebSocket-Key"})
                    return
                accept = _compute_ws_accept(ws_key)
                resp = (
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    f"Sec-WebSocket-Accept: {accept}\r\n\r\n"
                ).encode("latin-1")
                writer.write(resp)
                await writer.drain()
                upgraded = True
                await self._handle_websocket(reader, writer)
                return

            # Read HTTP request body if Content-Length present
            body = b""
            if "content-length" in headers:
                try:
                    content_length = int(headers["content-length"])
                except ValueError:
                    await self._send_json(writer, 400, "Bad Request", {"error": "Invalid Content-Length"})
                    return
                if content_length < 0 or content_length > MAX_HTTP_BODY_BYTES:
                    await self._send_json(writer, 413, "Payload Too Large", {"error": "Payload too large"})
                    return
                if content_length > 0:
                    body = await asyncio.wait_for(reader.readexactly(content_length), timeout=30.0)

            await self._route_http(method, path, headers, body, writer)
        except ValidationError as exc:
            status = 413 if exc.code == "FILE_TOO_LARGE" else 400
            reason = "Payload Too Large" if status == 413 else "Bad Request"
            await self._send_json(writer, status, reason, {"error": exc.code, "message": exc.message})
        except Exception as exc:
            logger.exception("Unhandled HTTP error: %s", exc)
            if not upgraded:
                try:
                    await self._send_json(writer, 500, "Internal Server Error", {"error": "INTERNAL_ERROR"})
                except Exception:
                    pass
        finally:
            if not upgraded:
                try:
                    writer.close()
                except Exception:
                    pass

    async def _route_http(
        self,
        method: str,
        path: str,
        headers: dict[str, str],
        body: bytes,
        writer: asyncio.StreamWriter,
    ) -> None:
        if method == "GET" and path == "/api/health":
            await self._send_json(writer, 200, "OK", self.app.get_health())
            return

        if method == "GET" and path == "/api/presets":
            payload = {
                "active_patch_id": self.app.state["patch_id"],
                "presets": self.app.store.list_presets(),
            }
            await self._send_json(writer, 200, "OK", payload)
            return

        if method == "POST":
            m = _PRESET_SAVE_RE.match(path)
            if m:
                raw_id = m.group(1)
                if not raw_id.isdigit():
                    raise ValidationError("INVALID_PATCH_ID", f"Invalid patch id '{raw_id}'")
                patch_id = int(raw_id)
                name_override: Optional[str] = None
                if body.strip():
                    try:
                        parsed_body = json.loads(body.decode("utf-8"))
                    except Exception as exc:
                        raise ValidationError("INVALID_JSON", f"Malformed JSON body: {exc}") from exc
                    if not isinstance(parsed_body, dict):
                        raise ValidationError("INVALID_JSON", "Body must be a JSON object")
                    if "name" in parsed_body:
                        name_override = parsed_body["name"]
                result = await self.app.handle_save_preset(patch_id, name=name_override)
                await self._send_json(writer, 200, "OK", result)
                return

            if path == "/api/files/nam":
                ctype = headers.get("content-type", "")
                filename, file_bytes = parse_multipart_file(ctype, body, field_name="file")
                result = self.app.store.save_nam_file(filename, file_bytes)
                await self._send_json(writer, 201, "Created", result)
                return

            if path == "/api/files/ir":
                ctype = headers.get("content-type", "")
                filename, file_bytes = parse_multipart_file(ctype, body, field_name="file")
                result = self.app.store.save_ir_file(filename, file_bytes)
                await self._send_json(writer, 201, "Created", result)
                return

        if method == "GET" and not path.startswith("/api/"):
            await self._serve_static(path, writer)
            return

        await self._send_json(writer, 404, "Not Found", {"error": "NOT_FOUND", "path": path})

    async def _serve_static(self, url_path: str, writer: asyncio.StreamWriter) -> None:
        decoded = unquote(url_path)
        if "\x00" in decoded or ".." in decoded or "\\" in decoded:
            await self._send_json(writer, 403, "Forbidden", {"error": "FORBIDDEN"})
            return

        rel = decoded.lstrip("/")
        if not rel or rel.endswith("/"):
            rel += "index.html"

        root = self.web_dir.resolve()
        candidate = (root / rel).resolve()
        try:
            candidate.relative_to(root)
        except ValueError:
            await self._send_json(writer, 403, "Forbidden", {"error": "FORBIDDEN"})
            return

        if not candidate.is_file():
            await self._send_json(writer, 404, "Not Found", {"error": "NOT_FOUND"})
            return

        mime = MIME_TYPES.get(candidate.suffix.lower(), "application/octet-stream")
        data = candidate.read_bytes()
        await self._send_http(writer, 200, "OK", data, content_type=mime)

    async def _handle_websocket(
        self,
        reader: asyncio.StreamReader,
        writer: asyncio.StreamWriter,
    ) -> None:
        client = WebSocketClient(writer)
        self._ws_clients.add(client)
        try:
            # Immediately push authoritative state_snapshot upon connect
            await client.send_json(self.app.build_state_snapshot(req_id=None))

            frag_buf = bytearray()
            frag_opcode: Optional[int] = None

            while not client.closed:
                opcode, payload, fin = await _read_ws_frame(reader)
                if opcode == 0x8:  # Close
                    break
                if opcode == 0x9:  # Ping
                    await client.send_pong(payload)
                    continue
                if opcode == 0xA:  # Pong
                    continue

                if opcode == 0x0:  # Continuation
                    if frag_opcode is None:
                        break
                    frag_buf.extend(payload)
                    if not fin:
                        continue
                    opcode = frag_opcode
                    payload = bytes(frag_buf)
                    frag_buf.clear()
                    frag_opcode = None
                elif not fin:
                    frag_opcode = opcode
                    frag_buf.clear()
                    frag_buf.extend(payload)
                    continue

                if opcode == 0x1:  # Text message
                    await self._handle_ws_text(client, payload.decode("utf-8", errors="replace"))
        except (asyncio.IncompleteReadError, ConnectionResetError, BrokenPipeError):
            pass
        except Exception as exc:
            logger.debug("WebSocket client closed with error: %s", exc)
        finally:
            self._ws_clients.discard(client)
            await client.close()

    async def _handle_ws_text(self, client: WebSocketClient, text: str) -> None:
        req_id: Any = None
        try:
            msg = json.loads(text)
            if not isinstance(msg, dict):
                raise ValidationError("INVALID_MESSAGE", "WebSocket message must be a JSON object")
            req_id = msg.get("req_id")
            msg_type = msg.get("type")

            if msg_type == "set_param":
                if "path" not in msg or "value" not in msg:
                    raise ValidationError("INVALID_MESSAGE", "set_param requires 'path' and 'value'")
                await self.app.handle_set_param(msg["path"], msg["value"], req_id=req_id)
            elif msg_type == "select_patch":
                if "patch_id" not in msg:
                    raise ValidationError("INVALID_MESSAGE", "select_patch requires 'patch_id'")
                await self.app.handle_select_patch(msg["patch_id"], req_id=req_id)
            elif msg_type == "toggle_sw":
                if "index" not in msg:
                    raise ValidationError("INVALID_MESSAGE", "toggle_sw requires 'index'")
                await self.app.handle_toggle_sw(msg["index"], req_id=req_id)
            else:
                raise ValidationError("UNKNOWN_TYPE", f"Unsupported message type '{msg_type}'")
        except ValidationError as exc:
            await client.send_json({
                "type": "error",
                "req_id": req_id,
                "code": exc.code,
                "message": exc.message,
            })
        except json.JSONDecodeError as exc:
            await client.send_json({
                "type": "error",
                "req_id": req_id,
                "code": "INVALID_JSON",
                "message": str(exc),
            })
        except Exception as exc:
            logger.exception("WS command error: %s", exc)
            await client.send_json({
                "type": "error",
                "req_id": req_id,
                "code": "INTERNAL_ERROR",
                "message": str(exc),
            })
