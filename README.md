# MQTT IoT Device Monitor

Command-line telemetry monitoring utility written in C (`libmosquitto` + `cJSON`) for Linux. Subscribes to IoT device telemetry topics over MQTT, validates and parses JSON payloads, tracks per-device state, flags threshold anomalies, persists logs to disk, and prints a session summary on graceful shutdown.

## Features

- **Asynchronous MQTT Client:** Connects to a broker via `libmosquitto`, subscribes to `iot/devices/+/telemetry`, and automatically re-subscribes upon reconnection.
- **Safe JSON Parsing:** Parses length-bounded payloads with `cJSON_ParseWithLength`, validates field types, and handles malformed JSON without crashing.
- **Real-Time Anomaly Detection:** Flags high temperature (`> 35.0 °C`), high humidity (`> 80.0 %`), and low battery (`< 20 %`) in console output, log files, and alert topics.
- **Device State Tracking & Logging:** Tracks up to 64 active devices in memory, optionally flushes timestamped entries to a log file, and outputs a fleet summary on `SIGINT` (`Ctrl+C`).

## Prerequisites (Ubuntu / Debian)

- **C Compiler & Build Tools:** `gcc` (C11 standard), `make`
- **C Libraries:** `libmosquitto-dev`, `libcjson-dev`
- **Broker & Simulator Environment:** `mosquitto`, `mosquitto-clients`, `python3` (with `paho-mqtt` if running the Python simulator)

```bash
sudo apt update
sudo apt install -y build-essential libmosquitto-dev libcjson-dev mosquitto mosquitto-clients python3 python3-paho-mqtt
```

## Build

Compile the binary using the provided `Makefile`:

```bash
make
```

To remove compiled binaries and temporary log files:

```bash
make clean
```

## Usage

```bash
./iot_monitor [-H host] [-P port] [-o log_file] [-h]
```

| Flag | Description | Default |
| :--- | :--- | :--- |
| `-H HOST` | MQTT broker hostname or IP address | `localhost` |
| `-P PORT` | MQTT broker port (`1–65535`) | `1883` |
| `-o FILE` | Path to append timestamped telemetry logs | Disabled (stdout only) |
| `-h` | Display CLI usage help and exit | — |

### Examples

Connect to a local broker with default settings (stdout only):
```bash
./iot_monitor
```

Connect to a specific broker and persist logs to disk:
```bash
./iot_monitor -H 127.0.0.1 -P 1883 -o telemetry.log
```

## MQTT Topic Structure & Message Format

### Topics
- **Telemetry Subscription:** `iot/devices/+/telemetry` (QoS 1) — wildcard `+` matches any single device ID segment (e.g., `iot/devices/sensor_01/telemetry`).
- **Alert Publication:** `iot/devices/<device_id>/alerts` — published whenever a sensor reading crosses a configured threshold.

### Telemetry Payload Format (JSON)
Incoming payloads must be valid UTF-8 JSON objects containing numeric fields for `temperature`, `humidity`, and `battery`. If `device_id` is omitted from the JSON body, it is extracted from the MQTT topic path.

```json
{
  "device_id": "sensor_01",
  "temperature": 23.8,
  "humidity": 48.2,
  "battery": 94
}
```

### Alert Thresholds
- **High Temperature:** `temperature > 35.0`
- **High Humidity:** `humidity > 80.0`
- **Low Battery:** `battery < 20`

## Starting the Broker and Simulator

1. **Start the local Mosquitto broker:**
   ```bash
   sudo service mosquitto start
   ```
   *(Or run `mosquitto -v` in a dedicated terminal to view live broker logs.)*

2. **Start the C telemetry monitor (Terminal 1):**
   ```bash
   ./iot_monitor -H localhost -P 1883 -o session.log
   ```

3. **Start the Python device simulator (Terminal 2):**
   ```bash
   python3 mqtt_simulator.py
   ```

## Testing Instructions & Results

To verify all functional and edge-case scenarios manually, open a subscriber terminal (`mosquitto_sub -h localhost -t "iot/#" -v`) alongside `./iot_monitor` and publish test payloads using `mosquitto_pub`:

| Scenario | Test Command / Action | Verified Result |
| :--- | :--- | :--- |
| **Broker Connection** | Start `./iot_monitor -H localhost -P 1883` | Connects and logs `[MQTT] Connected to broker. Subscribing to iot/devices/+/telemetry...` |
| **Multi-Device Telemetry** | Publish valid JSON for `sensor_01` and `sensor_02` | Both devices parsed, formatted with local timestamps, and tracked separately in `AppContext` |
| **High Temperature** | Publish payload with `"temperature": 39.5` | Flagged with `[ALERT: HIGH TEMP]` in stdout, log file, and MQTT alert topic |
| **High Humidity** | Publish payload with `"humidity": 86.0` | Flagged with `[ALERT: HIGH HUMIDITY]` in stdout, log file, and MQTT alert topic |
| **Low Battery** | Publish payload with `"battery": 12` | Flagged with `[ALERT: LOW BATTERY]` in stdout, log file, and MQTT alert topic |
| **Malformed JSON** | Publish `{bad_json: 123` or non-numeric fields | Logs `[WARN] Invalid JSON...` / `[WARN] Missing or non-numeric telemetry fields...` without crashing |
| **Broker Reconnect** | Run `sudo service mosquitto stop` then `start` | Logs unexpected disconnect, automatically reconnects, and re-subscribes to telemetry topic |
| **Graceful Exit** | Press `Ctrl+C` (`SIGINT`) | Disconnects cleanly, prints `--- Session Summary ---`, flushes log file, and exits with code `0` |

## Known Limitations

- **Fixed Device Capacity:** Tracks a maximum of `64` unique devices (`MAX_DEVICES = 64`) in a static array; messages from additional new device IDs beyond this limit are logged to stdout/file but not stored in the exit summary.
- **Unencrypted / Unauthenticated MQTT:** Connects over plaintext TCP (`port 1883`) without TLS certificates or username/password authentication.
- **No Persistent State Across Restarts:** Device states are held in volatile memory and reset when the process terminates (only formatted text logs persist on disk).
- **Hardcoded Alert Thresholds:** Temperature, humidity, and battery thresholds are compile-time constants rather than CLI flags or config-file parameters.
