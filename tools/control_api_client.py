#!/usr/bin/env python3
"""Minimal PitchNet Control API client (NDJSON over TCP)."""

from __future__ import annotations

import argparse
import json
import os
import socket
import sys
from pathlib import Path


def discovery_path() -> Path:
    # JUCE (this PitchNet tree) maps userApplicationDataDirectory → ~/Library
    return Path.home() / "Library" / "PitchNet" / "control" / "instance.json"


def load_endpoint() -> tuple[str, int]:
    path = discovery_path()
    if not path.is_file():
        raise SystemExit(f"discovery missing: {path} (is PitchNet Dev loaded?)")
    data = json.loads(path.read_text())
    return str(data.get("host", "127.0.0.1")), int(data["port"])


def rpc(method: str, params: dict | None = None, *, host: str, port: int, req_id: int = 1) -> dict:
    payload = {"id": req_id, "method": method, "params": params or {}}
    line = json.dumps(payload, separators=(",", ":")) + "\n"
    with socket.create_connection((host, port), timeout=15) as sock:
        sock.sendall(line.encode("utf-8"))
        buf = b""
        while b"\n" not in buf:
            chunk = sock.recv(65536)
            if not chunk:
                break
            buf += chunk
    if not buf:
        raise SystemExit("empty response")
    return json.loads(buf.split(b"\n", 1)[0].decode("utf-8"))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("method", help="ping|list_clips|get_notes|get_pitch_curve|update_notes|undo")
    parser.add_argument("--params", default="{}", help="JSON object of params")
    parser.add_argument("--host")
    parser.add_argument("--port", type=int)
    args = parser.parse_args()

    if args.host and args.port:
        host, port = args.host, args.port
    else:
        host, port = load_endpoint()

    params = json.loads(args.params)
    resp = rpc(args.method, params, host=host, port=port)
    json.dump(resp, sys.stdout, indent=2, ensure_ascii=False)
    sys.stdout.write("\n")
    if not resp.get("ok", False):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
