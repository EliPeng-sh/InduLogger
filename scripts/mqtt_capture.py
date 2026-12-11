#!/usr/bin/env python3
"""M2.3 S5 evidence: subscribe to the device's MQTT topics and log every
message with timestamps. Public broker (broker.emqx.io), anonymous.
usage: mqtt_capture.py <seconds> <outfile> [topic_base]
topic_base default: indulogger/68EE8F5AEE24 (board MAC observed in boot log)
"""
import sys
import time

import paho.mqtt.client as mqtt

secs = int(sys.argv[1]) if len(sys.argv) > 1 else 120
outfile = sys.argv[2] if len(sys.argv) > 2 else "/mnt/c/temp/mqtt_capture.txt"
base = sys.argv[3] if len(sys.argv) > 3 else "indulogger/68EE8F5AEE24"

lines = []


def log(s):
    stamp = time.strftime("%H:%M:%S")
    lines.append(f"[{stamp}] {s}")
    print(f"[{stamp}] {s}", flush=True)


def on_connect(c, u, f, rc, props=None):
    log(f"CONNECTED rc={rc}")
    c.subscribe(f"{base}/#", qos=1)
    log(f"SUBSCRIBED {base}/#")


def on_message(c, u, msg):
    payload = msg.payload.decode("utf-8", "replace")
    log(f"MSG topic={msg.topic} qos={msg.qos} retain={msg.retain} bytes={len(msg.payload)} payload={payload!r}")


c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="m23evidence")
c.on_connect = on_connect
c.on_message = on_message
log(f"connecting broker.emqx.io:1883 base={base}")
c.connect("broker.emqx.io", 1883, keepalive=30)
c.loop_start()
t0 = time.time()
while time.time() - t0 < secs:
    time.sleep(1)
c.loop_stop()
c.disconnect()
log("DISCONNECTED (capture end)")
with open(outfile, "w") as f:
    f.write("\n".join(lines) + "\n")
print(f"WROTE {outfile}")
