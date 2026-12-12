#!/usr/bin/env python3
"""Receive optional Original Xbox & Xbox 360 UDP telemetry without sending console commands."""

import argparse
import datetime
import ipaddress
import json
import math
from pathlib import Path
import re
import socket
import time

PACKET_PATTERN = re.compile(r"^<SE-UDP seq=(\d+) tick=(\d+)> ?(.*)$", re.DOTALL)
TELEMETRY_PLATFORM_PATTERN = re.compile(r"\[Telemetry\]\s+platform=([A-Za-z0-9_-]+)")


def detect_platform(message: str) -> str | None:
    match = TELEMETRY_PLATFORM_PATTERN.search(message)
    if match:
        return match.group(1)
    if "Renderer_Xbox360" in message or "Xbox 360" in message or "XenosStats:" in message:
        return "xbox360"
    if "NV2A Video:" in message or "Renderer_Xbox " in message:
        return "xbox"
    return None


def parse_udp_payload(
    payload: bytes,
    source_ip: str = "127.0.0.1",
    source_port: int = 0,
    received_utc: str | None = None,
    received_monotonic: float | None = None,
) -> dict:
    text = payload.decode("utf-8", errors="replace")
    row = {
        "event": "packet",
        "received_utc": received_utc or datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "received_monotonic": time.monotonic() if received_monotonic is None else received_monotonic,
        "peer": source_ip,
        "peer_port": source_port,
        "bytes": len(payload),
        "at_packet_limit": len(payload) >= 1023,
        "raw": text,
    }
    match = PACKET_PATTERN.match(text)
    if match:
        msg = match[3]
        row.update(sequence=int(match[1]), tick_ms=int(match[2]), message=msg)
        detected = detect_platform(msg)
        if detected:
            row["platform"] = detected
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="JSONL evidence file", default=None)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=18194)
    parser.add_argument("--peer", help="Accept only this console's IPv4 address")
    parser.add_argument("--duration", type=float, default=300)
    parser.add_argument("--max-packets", type=int, default=20000)
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    try:
        for address in [args.bind, args.peer]:
            if address is not None and ipaddress.ip_address(address).version != 4:
                raise ValueError("IPv4 addresses are required")
    except ValueError as error:
        parser.error(str(error))
    if not 0 <= args.port <= 65535:
        parser.error("port must be between 0 and 65535; 0 selects a free receiver port")
    if not math.isfinite(args.duration) or args.duration <= 0 or args.max_packets <= 0:
        parser.error("duration and max-packets must be positive and finite")

    output = None
    if args.output and str(args.output):
        try:
            output = args.output.open("a", encoding="utf-8")
        except Exception as e:
            print(f"Warning: could not open output file: {e}", flush=True)

    packets = ignored = sequence_gaps = truncated_packets = 0
    expected_seq_by_peer: dict[str, int] = {}
    platform_by_peer: dict[str, str] = {}

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as receiver:
        receiver.bind((args.bind, args.port))
        ready = {"event": "listener_ready", "bind": args.bind, "port": receiver.getsockname()[1], "peer": args.peer}
        print(json.dumps(ready), flush=True)
        if output:
            output.write(json.dumps(ready) + "\n")
            output.flush()
        deadline = time.monotonic() + args.duration
        try:
            while packets < args.max_packets:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                receiver.settimeout(min(remaining, 0.5))
                try:
                    payload, source = receiver.recvfrom(2048)
                except socket.timeout:
                    continue
                if args.peer and source[0] != args.peer:
                    ignored += 1
                    continue

                row = parse_udp_payload(payload, source_ip=source[0], source_port=source[1])
                if "platform" in row:
                    platform_by_peer[source[0]] = row["platform"]
                elif source[0] in platform_by_peer:
                    row["platform"] = platform_by_peer[source[0]]

                if row.get("at_packet_limit"):
                    truncated_packets += 1
                if "sequence" in row:
                    seq = row["sequence"]
                    expected = expected_seq_by_peer.get(source[0])
                    if expected is not None and seq != expected:
                        sequence_gaps += 1
                    expected_seq_by_peer[source[0]] = seq + 1

                if output:
                    output.write(json.dumps(row) + "\n")
                    output.flush()
                packets += 1
                if not args.quiet:
                    out_preview = {
                        "sequence": row.get("sequence"),
                        "tick_ms": row.get("tick_ms"),
                        "message": row.get("message", row["raw"]),
                    }
                    if "platform" in row:
                        out_preview["platform"] = row["platform"]
                    print(json.dumps(out_preview, ensure_ascii=False), flush=True)
        except KeyboardInterrupt:
            pass
        summary = {
            "event": "listener_closed",
            "packets": packets,
            "ignored_peer_packets": ignored,
            "sequence_gaps": sequence_gaps,
            "truncated_packets": truncated_packets,
            "platforms": sorted(set(platform_by_peer.values())),
        }
        if output:
            output.write(json.dumps(summary) + "\n")
            output.close()
        print(json.dumps(summary), flush=True)


if __name__ == "__main__":
    main()
