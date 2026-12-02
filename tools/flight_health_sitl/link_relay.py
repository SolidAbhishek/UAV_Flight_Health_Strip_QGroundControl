#!/usr/bin/env python3
"""
MAVLink link relay with fault injection, used to test the QGC Flight Health Strip.

    ArduPilot SITL (TCP :5760)  <==>  relay  <==>  QGroundControl (UDP :14550)

QGC auto-connects to UDP 14550, so it only ever talks to the relay. The relay forwards
whole MAVLink frames and can drop them to simulate a degraded or lost telemetry link.

Control (either type in this terminal, or send a UDP datagram to 127.0.0.1:14600):
    up            forward everything (healthy link)
    loss <pct>    randomly drop <pct>% of vehicle->GCS frames (degraded link)
    down          drop everything in both directions (link loss)
    status        print counters
"""
import argparse
import random
import select
import socket
import sys
import time


class MavFramer:
    """Splits a byte stream into complete MAVLink v1/v2 frames."""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data):
        self.buf += data
        frames = []
        while True:
            # resync to a start-of-frame marker
            start = -1
            for i, b in enumerate(self.buf):
                if b in (0xFD, 0xFE):
                    start = i
                    break
            if start < 0:
                self.buf.clear()
                break
            if start:
                del self.buf[:start]
            if len(self.buf) < 3:
                break
            plen = self.buf[1]
            if self.buf[0] == 0xFE:
                total = 8 + plen
            else:
                total = 12 + plen + (13 if (self.buf[2] & 0x01) else 0)
            if len(self.buf) < total:
                break
            frames.append(bytes(self.buf[:total]))
            del self.buf[:total]
        return frames


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sitl", default="127.0.0.1:5760", help="SITL TCP endpoint")
    ap.add_argument("--gcs", default="127.0.0.1:14550", help="GCS UDP endpoint")
    ap.add_argument("--control", type=int, default=14600, help="UDP control port")
    args = ap.parse_args()

    shost, sport = args.sitl.split(":")
    ghost, gport = args.gcs.split(":")
    gcs_addr = (ghost, int(gport))

    while True:
        try:
            tcp = socket.create_connection((shost, int(sport)), timeout=2)
            break
        except OSError:
            print(f"waiting for SITL on {args.sitl} ...", flush=True)
            time.sleep(1)
    tcp.setblocking(False)
    print(f"connected to SITL {args.sitl}; forwarding to GCS udp {args.gcs}", flush=True)

    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("0.0.0.0", 0))           # ephemeral source port; QGC replies here
    ctl = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    ctl.bind(("127.0.0.1", args.control))

    framer = MavFramer()
    mode, loss = "up", 0.0
    stats = {"fwd": 0, "drop": 0}

    def command(line):
        nonlocal mode, loss
        parts = line.strip().split()
        if not parts:
            return "?"
        if parts[0] == "up":
            mode, loss = "up", 0.0
        elif parts[0] == "down":
            mode = "down"
        elif parts[0] == "loss" and len(parts) == 2:
            mode, loss = "up", max(0.0, min(100.0, float(parts[1])))
        elif parts[0] != "status":
            return f"unknown command: {line.strip()}"
        return f"link={mode} loss={loss:.0f}% fwd={stats['fwd']} drop={stats['drop']}"

    inputs = [tcp, udp, ctl] + ([sys.stdin] if sys.stdin.isatty() else [])
    while True:
        readable, _, _ = select.select(inputs, [], [], 1.0)
        for s in readable:
            if s is tcp:
                data = tcp.recv(65536)
                if not data:
                    print("SITL closed the connection", flush=True)
                    return
                for frame in framer.feed(data):
                    if mode == "down" or (loss and random.uniform(0, 100) < loss):
                        stats["drop"] += 1
                        continue
                    udp.sendto(frame, gcs_addr)
                    stats["fwd"] += 1
            elif s is udp:
                data, _ = udp.recvfrom(65536)
                if mode != "down":
                    tcp.sendall(data)
            elif s is ctl:
                data, addr = ctl.recvfrom(1024)
                reply = command(data.decode(errors="ignore"))
                print(f"[ctl] {data.decode(errors='ignore').strip()} -> {reply}", flush=True)
                ctl.sendto(reply.encode(), addr)
            else:
                print(command(sys.stdin.readline()), flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
