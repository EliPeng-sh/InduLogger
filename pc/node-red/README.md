# InduLogger Node-RED Dashboard (M2.4 §2.1.2)

Node-RED flow that renders the InduLogger MQTT stream (M2.3 topics) as a
live dashboard: environment charts, device status indicator, and a command
injector for downlink testing.

## Import

1. Install Node-RED (v3+; developed against node v22) and the dashboard palette:
   ```bash
   npm install -g node-red node-red-dashboard
   ```
2. Start Node-RED: `node-red` (web UI at http://localhost:1880).
3. Menu (top right) → Import → select `flows.json` → Deploy.

The dashboard itself is at **http://localhost:1880/ui**.

## What the flow shows

| Widget | Source topic | Notes |
|---|---|---|
| temp_c / hum %R / press hPa charts | `indulogger/<chipid>/data` (CSV, first row is a header) | rolling 30 min window |
| Device state text | `indulogger/<chipid>/status` + data activity | "online" / "offline" via a 60 s staleness timer (D5: no MQTT LWT — the ESP-side broker config is frozen by M2.3 C13) |
| debug nodes | all three topics incl. `indulogger/<chipid>/diag` | raw payloads for bench checks |
| ping button (Device group) | publishes `{"ping":"dashboard"}` to `.../cmd` | ESP logs `MQTT_EVENT_DATA` — A2 downlink probe |

## Things to adjust for your rig (hardcoded points)

- **Broker**: default is the public `broker.emqx.io:1883` (M2.3 D1). Change the
  `broker_emqx` config node for a local broker.
- **chipid**: the cmd-inject topic hardcodes `68EE8F5AEE24` (this board's STA
  MAC). Replace with your device's chipid, or swap for an inject node with
  `msg.topic` set per-send.
- **Staleness threshold**: 60 s (trigger node `staleness_offline`, extend mode).
  Data arrives every 500 ms and status/keepalive traffic keeps it fed; anything
  quieter than 60 s flips the indicator to "offline".

## Running it

```bash
# one-time: install into the user config dir (NOT npm -g; the palette must
# land in ~/.node-red or the ui_* nodes deploy as unknown)
npm install -g node-red          # runtime only
cd ~/.node-red && npm i node-red-dashboard

# start (foreground recommended; a session-scoped nohup dies with the WSL VM)
node-red                         # editor http://localhost:1880, UI at /ui

# headless deploy of flows.json (admin API v2 — key is "flows", not "nodes"):
#   GET /flows to confirm the service is alive, wrap the file as
#   {"flows": [...], "credentials": {}}, POST with header
#   Node-RED-API-Version: v2
```

The flow persists in `~/.node-red/flows.json` across restarts; flows import
cleanly via the editor UI as well.
