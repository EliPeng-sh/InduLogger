#!/usr/bin/env python3
"""M2.3 A2 downlink closure: publish a test message to indulogger/<chipid>/cmd
and verify the ESP logs it via MQTT_EVENT_DATA (check ESP serial capture).

usage: mqtt_cmd_test.py <chipid> [message]
  chipid: 12-hex ESP MAC, e.g. 68EE8F5AEE24 (indulogger/68EE8F5AEE24/cmd)
"""
import sys
import paho.mqtt.client as mqtt

BROKER = "broker.emqx.io"
PORT = 1883


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    chipid = sys.argv[1]
    msg = sys.argv[2] if len(sys.argv) > 2 else "led-on"
    topic = f"indulogger/{chipid}/cmd"

    cli = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv311)
    ok = []

    def on_connect(c, u, f, rc, props=None):
        ok.append(rc == 0)

    def on_publish(c, u, mid, rc=None, props=None):
        print(f"PUBLISHED mid={mid} -> {topic}: {msg}")

    cli.on_connect = on_connect
    cli.on_publish = on_publish
    cli.connect(BROKER, PORT, keepalive=30)
    cli.loop_start()
    for _ in range(50):
        if ok:
            break
        import time
        time.sleep(0.1)
    if not ok:
        print("FAIL: no CONNACK from broker")
        return 1
    cli.publish(topic, msg, qos=1)
    import time
    time.sleep(2.0)  # allow PUBACK round-trip
    cli.loop_stop()
    cli.disconnect()
    print(f"OK: sent '{msg}' to {topic}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
