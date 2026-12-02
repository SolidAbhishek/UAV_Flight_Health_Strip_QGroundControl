#!/usr/bin/env python3
"""
Fault injection for the QGC Flight Health Strip against ArduPilot SITL.

Talks to SITL on its second MAVLink port (TCP :5762, SERIAL1) so it does not interfere with
the QGC link, and to link_relay.py's control port for link faults.

    health_scenario.py battery 25        # set remaining battery to 25 %  (Warning)
    health_scenario.py battery 10        #                          10 %  (Critical)
    health_scenario.py gps sats 5        # simulated satellites -> 5     (Warning)
    health_scenario.py gps off           # disable simulated GPS         (Critical, no fix)
    health_scenario.py gps on            # restore GPS
    health_scenario.py link loss 40      # 40 % packet loss              (Warning)
    health_scenario.py link down         # link loss                     (Critical)
    health_scenario.py link up           # restore link
    health_scenario.py reset             # everything healthy again
    health_scenario.py demo              # scripted end-to-end run for the video
"""
import socket
import sys
import time

from pymavlink import mavutil

SITL = "tcp:127.0.0.1:5762"
RELAY_CTL = ("127.0.0.1", 14600)

_mav = None


def mav():
    global _mav
    if _mav is None:
        _mav = mavutil.mavlink_connection(SITL, source_system=254, source_component=190)
        _mav.wait_heartbeat(timeout=10)
    return _mav


def set_param(name, value):
    m = mav()
    m.mav.param_set_send(m.target_system, m.target_component, name.encode(), float(value),
                         mavutil.mavlink.MAV_PARAM_TYPE_REAL32)
    deadline = time.time() + 3
    while time.time() < deadline:
        msg = m.recv_match(type="PARAM_VALUE", blocking=True, timeout=0.5)
        if msg and msg.param_id == name:
            print(f"  {name} = {msg.param_value:g}")
            return True
    print(f"  !! no ack for {name} (param may not exist in this firmware)")
    return False


def battery(pct):
    m = mav()
    # MAV_CMD_BATTERY_RESET: param1 = battery bitmask, param2 = remaining percentage
    m.mav.command_long_send(m.target_system, m.target_component,
                            mavutil.mavlink.MAV_CMD_BATTERY_RESET, 0, 0xFF, float(pct), 0, 0, 0, 0, 0)
    ack = m.recv_match(type="COMMAND_ACK", blocking=True, timeout=3)
    print(f"  battery -> {pct}%  ack={ack.result if ack else 'none'}")


def gps(action, arg=None):
    if action == "off":
        set_param("SIM_GPS1_ENABLE", 0)
    elif action == "on":
        set_param("SIM_GPS1_ENABLE", 1)
    elif action == "sats":
        set_param("SIM_GPS1_NUMSATS", int(arg))


def link(*cmd):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(2)
    s.sendto(" ".join(cmd).encode(), RELAY_CTL)
    try:
        print("  relay:", s.recvfrom(1024)[0].decode())
    except socket.timeout:
        print("  !! link_relay.py not responding on", RELAY_CTL)


def reset():
    link("up")
    gps("on")
    gps("sats", 10)
    battery(100)


def step(title, pause):
    print(f"\n=== {title}  (holding {pause}s)")


def demo():
    hold = 12
    step("Baseline: everything healthy", 0); reset(); time.sleep(hold)

    step("Battery 25% -> Warning", hold); battery(25); time.sleep(hold)
    step("Battery 24% -> still Warning, NO duplicate alert", hold); battery(24); time.sleep(hold)
    step("Battery 10% -> Critical", hold); battery(10); time.sleep(hold)
    step("Battery restored", hold); battery(100); time.sleep(hold)

    step("GPS 5 satellites -> Warning", hold); gps("sats", 5); time.sleep(hold)
    step("GPS disabled -> Critical (no fix)", hold); gps("off"); time.sleep(hold)
    step("GPS restored", hold); gps("on"); gps("sats", 10); time.sleep(hold + 8)

    step("Link 40% packet loss -> Warning", hold); link("loss", "40"); time.sleep(hold)
    step("Link down -> Critical", hold); link("down"); time.sleep(hold)
    step("Link restored", hold); link("up"); time.sleep(hold)
    print("\nDemo complete.")


def main(argv):
    if not argv:
        print(__doc__)
        return 1
    cmd, rest = argv[0], argv[1:]
    if cmd == "battery":
        battery(float(rest[0]))
    elif cmd == "gps":
        gps(*rest)
    elif cmd == "link":
        link(*rest)
    elif cmd == "reset":
        reset()
    elif cmd == "demo":
        demo()
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
