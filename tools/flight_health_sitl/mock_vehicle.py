#!/usr/bin/env python3
"""
Minimal MAVLink mock vehicle for exercising the Flight Health Strip without SITL.

Streams HEARTBEAT / SYS_STATUS / BATTERY_STATUS / GPS_RAW_INT to QGC on UDP 14550 and takes
fault-injection commands on UDP 14601 (or stdin):

    battery <pct>      gps <sats> <fix>      link up|down|loss <pct>      status

Real-world testing should use ArduPilot SITL (run_sitl.sh + link_relay.py + health_scenario.py);
this script exists for quick UI iteration and CI-style smoke tests.
"""
import argparse
import random
import select
import socket
import sys
import time

from pymavlink.dialects.v20 import ardupilotmega as mavlink


class Sink:
    def __init__(self, sock, addr):
        self.sock, self.addr = sock, addr

    def write(self, buf):
        self.sock.sendto(buf, self.addr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gcs", default="127.0.0.1:14550")
    ap.add_argument("--control", type=int, default=14601)
    args = ap.parse_args()
    host, port = args.gcs.split(":")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", 0))
    ctl = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    ctl.bind(("127.0.0.1", args.control))
    mav = mavlink.MAVLink(Sink(sock, (host, int(port))), srcSystem=1, srcComponent=1)

    state = {"battery": 90.0, "sats": 12, "fix": 3, "link": "up", "loss": 0.0}

    def command(line):
        p = line.split()
        try:
            if p[0] == "battery":
                state["battery"] = float(p[1])
            elif p[0] == "gps":
                state["sats"] = int(p[1])
                state["fix"] = int(p[2]) if len(p) > 2 else state["fix"]
            elif p[0] == "link":
                if p[1] == "loss":
                    state["link"], state["loss"] = "up", float(p[2])
                else:
                    state["link"], state["loss"] = p[1], 0.0
        except (IndexError, ValueError):
            return "bad command"
        return str(state)

    def send(msg):
        if state["link"] == "down" or (state["loss"] and random.uniform(0, 100) < state["loss"]):
            mav.seq = (mav.seq + 1) % 256   # consume a sequence number so QGC sees the loss
            return
        mav.send(msg)

    lat, lon = int(-35.363261e7), int(149.165230e7)
    t0 = time.time()
    next_hb = next_fast = 0.0
    print(f"mock vehicle -> udp {args.gcs}, control udp :{args.control}", flush=True)
    inputs = [sock, ctl] + ([sys.stdin] if sys.stdin.isatty() else [])
    while True:
        now = time.time()
        if now >= next_hb:
            next_hb = now + 1.0
            send(mav.heartbeat_encode(mavlink.MAV_TYPE_QUADROTOR, mavlink.MAV_AUTOPILOT_ARDUPILOTMEGA,
                                      mavlink.MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 0, mavlink.MAV_STATE_STANDBY))
            pct = int(state["battery"])
            send(mav.sys_status_encode(0, 0, 0, 500, 12000 + pct * 40, 500, pct, 0, 0, 0, 0, 0, 0))
            send(mav.battery_status_encode(0, mavlink.MAV_BATTERY_FUNCTION_ALL, mavlink.MAV_BATTERY_TYPE_LIPO,
                                           32767, [12000 + pct * 40] + [65535] * 9, 500, -1, -1, pct))
        if now >= next_fast:
            next_fast = now + 0.2
            fix = state["fix"]
            send(mav.gps_raw_int_encode(int((now - t0) * 1e6), fix,
                                        lat if fix >= 2 else 0, lon if fix >= 2 else 0, 584000,
                                        80 if fix >= 3 else 9999, 120, 0, 0, state["sats"]))
            send(mav.attitude_encode(int((now - t0) * 1000), 0, 0, 0, 0, 0, 0))

        r, _, _ = select.select(inputs, [], [], 0.05)
        for s in r:
            if s is ctl:
                data, addr = ctl.recvfrom(1024)
                reply = command(data.decode())
                print("[ctl]", data.decode().strip(), "->", reply, flush=True)
                ctl.sendto(reply.encode(), addr)
            elif s is sock:
                sock.recvfrom(65536)    # ignore GCS requests
            else:
                print(command(sys.stdin.readline()), flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
