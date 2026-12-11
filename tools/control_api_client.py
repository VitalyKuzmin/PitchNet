#!/usr/bin/env python3
"""PitchNet Control API client (NDJSON over TCP).

Discovery (macOS JUCE → ~/Library):
  PitchNet/control/instance.json
  PitchNet/control/instances.json
  PitchNet/control/instances/<id>.json
"""

from __future__ import annotations

import argparse
import json
import socket
import sys
from pathlib import Path
from typing import Any


def control_dir() -> Path:
    return Path.home() / "Library" / "PitchNet" / "control"


def discovery_path() -> Path:
    return control_dir() / "instance.json"


def registry_path() -> Path:
    return control_dir() / "instances.json"


def list_instances() -> list[dict[str, Any]]:
    path = registry_path()
    if not path.is_file():
        primary = discovery_path()
        if primary.is_file():
            return [json.loads(primary.read_text())]
        return []
    data = json.loads(path.read_text())
    if isinstance(data, dict):
        items = data.get("instances") or []
    else:
        items = data
    return list(items) if isinstance(items, list) else []


def load_endpoint(
    *,
    host: str | None = None,
    port: int | None = None,
    instance_id: str | None = None,
) -> tuple[str, int, dict[str, Any] | None]:
    if host and port:
        return host, port, None

    instances = list_instances()
    chosen: dict[str, Any] | None = None
    if instance_id:
        for it in instances:
            if str(it.get("instance_id")) == instance_id:
                chosen = it
                break
        if chosen is None:
            raise SystemExit(f"instance_id not found: {instance_id}")
    elif discovery_path().is_file():
        chosen = json.loads(discovery_path().read_text())
    elif instances:
        chosen = instances[-1]
    else:
        raise SystemExit(
            f"discovery missing: {discovery_path()} (is PitchNet Dev loaded?)"
        )

    return str(chosen.get("host", "127.0.0.1")), int(chosen["port"]), chosen


def rpc(
    method: str,
    params: dict | None = None,
    *,
    host: str,
    port: int,
    req_id: int = 1,
    timeout: float = 20.0,
) -> dict:
    payload = {"id": req_id, "method": method, "params": params or {}}
    line = json.dumps(payload, separators=(",", ":")) + "\n"
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.sendall(line.encode("utf-8"))
        buf = b""
        while True:
            chunk = sock.recv(1 << 20)
            if not chunk:
                break
            buf += chunk
            if b"\n" in buf and buf.strip().endswith(b"}"):
                break
    if not buf:
        raise SystemExit("empty response")
    return json.loads(buf.decode("utf-8").strip())


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "method",
        nargs="?",
        help="RPC method, or 'instances' to list discovery registry",
    )
    parser.add_argument("--params", default="{}", help="JSON object of params")
    parser.add_argument("--host")
    parser.add_argument("--port", type=int)
    parser.add_argument("--instance-id", help="Target a specific Control API instance")
    args = parser.parse_args()

    if not args.method or args.method == "instances":
        json.dump(list_instances(), sys.stdout, indent=2, ensure_ascii=False)
        sys.stdout.write("\n")
        return

    host, port, meta = load_endpoint(
        host=args.host, port=args.port, instance_id=args.instance_id
    )
    params = json.loads(args.params)
    resp = rpc(args.method, params, host=host, port=port)
    if meta:
        resp.setdefault("_endpoint", {"host": host, "port": port, "meta": meta})
    json.dump(resp, sys.stdout, indent=2, ensure_ascii=False)
    sys.stdout.write("\n")
    if not resp.get("ok", False):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
