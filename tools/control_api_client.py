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
    """Merge registry + per-instance files (registry can lag behind)."""
    by_id: dict[str, dict[str, Any]] = {}

    def _add(it: Any) -> None:
        if not isinstance(it, dict) or "port" not in it:
            return
        iid = str(it.get("instance_id") or it.get("port"))
        by_id[iid] = it

    path = registry_path()
    if path.is_file():
        data = json.loads(path.read_text())
        items = data.get("instances") if isinstance(data, dict) else data
        if isinstance(items, list):
            for it in items:
                _add(it)

    inst_dir = control_dir() / "instances"
    if inst_dir.is_dir():
        for f in sorted(inst_dir.glob("*.json")):
            try:
                _add(json.loads(f.read_text()))
            except (OSError, json.JSONDecodeError):
                continue

    if not by_id and discovery_path().is_file():
        _add(json.loads(discovery_path().read_text()))

    return list(by_id.values())


def pick_live_instance(
    instances: list[dict[str, Any]] | None = None,
    *,
    instance_id: str | None = None,
) -> dict[str, Any] | None:
    """Prefer a reachable instance with an active project / notes."""
    items = list(instances if instances is not None else list_instances())
    if instance_id:
        for it in items:
            if str(it.get("instance_id")) == instance_id:
                return it
        return None

    scored: list[tuple[int, dict[str, Any]]] = []
    for it in items:
        host = str(it.get("host", "127.0.0.1"))
        try:
            port = int(it["port"])
            resp = rpc("ping", host=host, port=port, timeout=2.0)
        except (OSError, SystemExit, KeyError, TypeError, ValueError, json.JSONDecodeError):
            continue
        if not resp.get("ok"):
            continue
        r = resp.get("result") or {}
        score = 0
        if r.get("hasProject"):
            score += 100
        if r.get("hasEditor"):
            score += 10
        score += int(r.get("note_count") or 0)
        scored.append((score, it))

    if not scored:
        return items[-1] if items else None
    scored.sort(key=lambda x: x[0])
    return scored[-1][1]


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

    if args.host and args.port:
        host, port, meta = args.host, args.port, None
    else:
        chosen = pick_live_instance(instance_id=args.instance_id)
        if chosen is None:
            raise SystemExit(
                f"no reachable PitchNet Control instance"
                + (f" ({args.instance_id})" if args.instance_id else "")
            )
        host = str(chosen.get("host", "127.0.0.1"))
        port = int(chosen["port"])
        meta = chosen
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
