# GD6 MQTT Remote Configuration Integration Protocol

[简体中文](./mqtt-remote-config-protocol.md) | [English](./mqtt-remote-config-protocol.en.md) | [返回项目导航 / Project navigation](../README.md)

> This document describes the implementation in the current repository. It is not an implementation-independent abstract specification. Server implementations, MQTT clients, and test cases should follow the current source behavior documented here; recheck the source after every firmware upgrade.

## 1. Protocol Overview

GD6 provides remote-configuration RPC through a dedicated MQTT client. This client is fully isolated from `mqtt_bridge` and has its own enable switch, broker, credentials, Client ID, TLS materials, and topics. In addition to request-response traffic, Remote Config proactively publishes a periodic aggregate status message. After the remote-configuration channel receives a request, a queue with a depth of 6 passes it to a dedicated worker. The worker first verifies the device login password, then invokes the shared `config_rpc` configuration core and publishes a response.

- Message encoding: UTF-8 JSON.
- Operations: `get`, `set`, and `restart`.
- Configuration domains: `ethernet`, `wifi`, `lora`, `cellular`, `mqtt_bridge`, and `station`.
- Maximum request payload: 4096 bytes.
- Requests, RPC responses, and proactive status messages use the configured `qos`; retain is fixed at `0` for responses and proactive status messages.
- The Web REST API also reuses `config_rpc`, but this document defines only the MQTT Remote Config channel.

The current implementation does not provide request deduplication, idempotency protection, transactions, retries, strict response ordering, or eventual-delivery guarantees. Callers should use a unique `request_id` for local correlation and timeout management.

## 2. MQTT Channel Configuration

Configuration is read from the `remote_config` object in `/spiffs/remote_config.json`. Source defaults are used when the file is missing or a field is invalid. The current repository's `data/remote_config.json` matches the source defaults: the channel is disabled by default and the broker is empty.

| Field | Meaning | Current Default and Rules |
| --- | --- | --- |
| `enabled` | Enables the dedicated Remote Config client | `false`; when disabled, configuration is loaded but the worker and MQTT client are not started |
| `broker_uri` | Broker URI | `""`; supports `mqtt://` and `mqtts://`, and the code also recognizes `wss://` as TLS; MQTT refuses to start when empty |
| `client_id` | Dedicated MQTT Client ID | `""`; when empty, runtime generates `{gateway_id}-cfg` |
| `username` | Broker username, also used as the user segment of default topics | `""`; no username is set on the broker connection, and default topics use `default` |
| `password` | MQTT broker password | `""`; this is not the device password used by request field `auth` |
| `qos` | QoS for request subscription and response publication | `1`; configuration loading accepts only `0` or `1`, otherwise the default is retained |
| `keepalive` | MQTT keepalive in seconds | `60`; configuration loading accepts 5–3600 |
| `clean_session` | Uses a clean session | `true` |
| `tls.use_bundle` | Uses the ESP-IDF CA bundle for TLS | `true`; when `false`, `/spiffs/remote_cfg_ca.pem` is loaded, and MQTT does not start if loading fails |
| `tls.client_auth` | Enables client-certificate authentication | `false`; when `true`, `/spiffs/remote_cfg_client.crt` and `/spiffs/remote_cfg_client.key` are loaded, and MQTT does not start if either fails |
| `topic_req` | Request-topic override | `""`; a non-empty value completely replaces the default template |
| `topic_resp` | Shared-topic override for RPC responses and proactive status messages | `""`; a non-empty value completely replaces the default template |

Fixed runtime parameters:

| Parameter | Current Value |
| --- | --- |
| Default Client ID | `{gateway_id}-cfg` |
| Default request topic | `/gd6/{username_or_default}/cfg/req/{gateway_id}` |
| Default response topic | `/gd6/{username_or_default}/cfg/resp/{gateway_id}` |
| Request queue depth | 6 |
| Maximum payload | 4096 bytes |
| Response and proactive-status retain | 0 |
| Network reconnect interval | 5000 ms |
| Network timeout | 10000 ms |

In the current repository, `gateway_ID` is `5a53012a00000288`, while `username`, `topic_req`, and `topic_resp` are empty. The expanded defaults are therefore:

```text
client_id: 5a53012a00000288-cfg
request:   /gd6/default/cfg/req/5a53012a00000288
response:  /gd6/default/cfg/resp/5a53012a00000288
```

This is only an expanded example based on the current repository's factory data. Before integration testing, use the device's actual `gateway_ID`, `username`, and custom topic configuration.

## 3. Request and Response Envelopes

### 3.1 Request Envelope

```json
{
  "request_id": "req-001",
  "auth": "<device-login-password>",
  "op": "get",
  "domain": "ethernet",
  "data": {}
}
```

| Field | Type | Rules |
| --- | --- | --- |
| `request_id` | string | Recommended and expected to be unique for every request; a string is echoed unchanged. The response contains `""` when it is missing or not a string |
| `auth` | string | Required; verified by `auth_verify_password()`. This is the device's web login password, not the MQTT broker password |
| `op` | string | Required; supports `get`, `set`, and `restart` |
| `domain` | string | Required and used for dispatch by `get` and `set`; unused by `restart` |
| `data` | JSON value | `get` normally sends `{}` and ignores its contents; `set` sends a domain object; `restart` sends an object containing `type` |

### 3.2 Successful Response

```json
{
  "request_id": "req-001",
  "domain": "ethernet",
  "code": 200,
  "data": {
    "is_dhcp": true,
    "power_on": true
  },
  "error": null
}
```

### 3.3 Error Response

```json
{
  "request_id": "req-001",
  "code": 401,
  "data": null,
  "error": "unauthorized"
}
```

The response always attempts to include `request_id`, `code`, `data`, and `error`. After `get` or `set` enters domain dispatch, the response includes `domain` whenever the request contained a string `domain`, regardless of success or a domain-level failure. Responses for authentication failure, invalid top-level JSON, unknown `op`, and `restart` may omit `domain`.

`request_id` is used only for correlation. The firmware does not cache, deduplicate, or reject duplicate IDs. Republishing `set` or `restart` repeats its side effects.

## 4. Operations

### 4.1 `get`

`op=get` reads the current persistent configuration and selected runtime state for `domain`. The six existing configuration domains return persistent configuration plus selected runtime state; the three new status domains read instantaneous runtime state only and do not accept SET. Dynamic fields vary with the sampling time, but they use the same field set, JSON types, and generation rules as the corresponding REST endpoints. `data` is ignored. Success returns `code=200`, with the result in response `data`.

### 4.2 `set`

`op=set` serializes request `data` and passes it to the corresponding domain. Every field is an optional incremental field, but domains handle missing values, empty values, and invalid types differently. Follow the domain-specific rules in section 5. Success usually returns `applied=true`, but this does not necessarily mean that no restart is required or that the remote service has reconnected.

### 4.3 `restart`

`restart` dispatches only on `data.type`. Request `domain` is not processed, and the response does not echo it. The only supported types are `lora` and `system`.

```json
{
  "request_id": "restart-lora-001",
  "auth": "<device-login-password>",
  "op": "restart",
  "domain": "lora",
  "data": {
    "type": "lora"
  }
}
```

> **Dangerous operation:** `type=lora` synchronously stops the LoRa packet forwarder, waits for the old task to exit, resets the SX1302, and restarts it. It may block for approximately 30 seconds in the worst case. `type=system` cold-restarts the entire device about 800 ms after publishing the response. Neither operation has deduplication protection.

```json
{
  "request_id": "restart-lora-001",
  "code": 200,
  "data": {
    "restarted": true
  },
  "error": null
}
```

```json
{
  "request_id": "restart-system-001",
  "code": 200,
  "data": {
    "restarting": true
  },
  "error": null
}
```

### 4.4 Proactive Periodic Device Status

Immediately after the Remote Config MQTT connection succeeds, the device publishes an aggregate status message to the existing `topic_resp`; it then publishes once every 60 seconds. This message is not a client RPC response, but it reuses the response envelope, configured `qos`, and `retain=0`. Its fixed envelope fields are `request_id: "periodic-status"` and `domain: "periodic_status"`.

```json
{
  "request_id": "periodic-status",
  "domain": "periodic_status",
  "code": 200,
  "data": {
    "system": {},
    "ethernet": {},
    "wifi_ap": {},
    "lora": {},
    "spiffs": {}
  },
  "error": null
}
```

The outer `domain: "periodic_status"` distinguishes proactive periodic reports from RPC responses; it is not a queryable RPC domain. The `data` object is still generated through the same `config_rpc_get("status")` logic used by `GET /api/status` and MQTT `op=get, domain=status`. If status generation fails, the device publishes `code: 500`, `data: null`, and a specific `error`; if the envelope itself cannot be serialized, that report is skipped and the device logs the failure.

Reports are neither cached nor replayed while disconnected. After reconnection, the device immediately publishes the latest status and restarts the 60-second interval. The connection generation is checked both before status generation and immediately before publish. If the connection changes during generation, the stale message is discarded, and the next cycle generates and publishes one fresh report for the new connection. If a long-running RPC blocks the worker across multiple intervals, the worker publishes only the latest status once and does not catch up historical intervals.

Proactive messages do not increment `rx_request_count` or `auth_fail_count`, and do not change `last_request_ms` or `last_op`. After they use the existing publish entry point, they increment `tx_response_count`. This counter still indicates only that firmware called the asynchronous publish API; it does not prove that the broker acknowledged the message through PUBACK.

## 5. Configuration Domain Reference

### 5.1 ethernet

#### GET Response Fields

```json
{
  "request_id": "get-ethernet-001",
  "domain": "ethernet",
  "code": 200,
  "data": {
    "is_dhcp": true,
    "static_ip": "192.168.1.50",
    "static_netmask": "255.255.255.0",
    "static_gateway": "192.168.1.1",
    "static_dns_main": "223.5.5.5",
    "static_dns_backup": "114.114.114.114",
    "power_on": true
  },
  "error": null
}
```

| Field | Type | Meaning |
| --- | --- | --- |
| `is_dhcp` | boolean | Corresponds to persistent field `use_dhcp` |
| `static_ip` | string | Static IPv4 address |
| `static_netmask` | string | Static subnet mask |
| `static_gateway` | string | Static gateway |
| `static_dns_main` | string | Primary DNS |
| `static_dns_backup` | string | Backup DNS |
| `power_on` | boolean | Current configured W5500 power switch; defaults to `true` when missing from an old configuration |

#### Writable SET Fields

All seven fields above are writable and optional. The current implementation strictly checks only that `power_on` is boolean; `is_dhcp` and address strings have no format validation. Missing fields retain their old values. If the old configuration cannot be read, the defaults shown above are used. Writes use backup-protected `/spiffs/eth_config.json`.

```json
{
  "request_id": "set-ethernet-001",
  "auth": "<device-login-password>",
  "op": "set",
  "domain": "ethernet",
  "data": {
    "is_dhcp": true,
    "power_on": true
  }
}
```

#### Validation and Preservation Rules

- `power_on` exists but is not boolean: `400`, with `error="power_on must be boolean"`.
- An address field is missing or not a string: retain the old value, or use the default if no old value exists.
- `is_dhcp` has no independent type-rejection logic; clients must send a standard JSON boolean.
- An invalid configuration shape, write failure, Ethernet operation-lock failure, or hardware power failure returns `500`.

#### Successful Response

```json
{
  "request_id": "set-ethernet-001",
  "domain": "ethernet",
  "code": 200,
  "data": {
    "applied": true,
    "power_on": true
  },
  "error": null
}
```

#### Runtime Side Effects

When `power_on` changes, the route manager is updated and W5500 power is switched immediately. Static network parameters are only written to configuration; the current `set` path does not explicitly restart the Ethernet interface.

### 5.2 wifi

#### GET Response Fields

```json
{
  "request_id": "get-wifi-001",
  "domain": "wifi",
  "code": 200,
  "data": {
    "enabled": true,
    "ssid": "GD6-5A53012A00000288",
    "password_set": true,
    "channel": 1,
    "max_connections": 4,
    "sta": {
      "enabled": false,
      "ssid": "",
      "password_set": false
    }
  },
  "error": null
}
```

`password_set` and `sta.password_set` indicate only whether the corresponding password is non-empty. GET never returns password text.

#### Writable SET Fields

| Field | Type | Rules |
| --- | --- | --- |
| `enabled` | boolean | Optional; must be a boolean when present |
| `ssid` | string | Optional backward-compatibility field; accepted but ignored, and cannot update the Soft-AP SSID |
| `password` | string | SET-only; a non-empty value updates the Soft-AP password, while an empty string retains the old password; the fixed `char[65]` buffer retains at most 64 bytes |
| `channel` | number | Optional; the RPC layer converts it directly to `uint8_t`; clients should use a valid Wi-Fi channel |
| `max_connections` | number | Optional; the RPC layer converts it directly to `uint8_t`; clients should use a positive integer |
| `sta.enabled` | boolean | Field inside the STA object; must be a boolean when present. If omitted, the stored STA-enabled flag is left unchanged |
| `sta.ssid` | string | A non-empty value updates the persistent SSID. If omitted or empty, the stored SSID is left unchanged and this reconfiguration uses the value read back from storage. An empty string does not disable STA |
| `sta.password` | string | SET-only; when omitted or empty, both the file and this reconfiguration use the old password; it cannot be cleared with an empty string |

`password_set` and `sta.password_set` are GET-only status fields and are not processed by SET.

```json
{
  "request_id": "set-wifi-001",
  "auth": "<device-login-password>",
  "op": "set",
  "domain": "wifi",
  "data": {
    "enabled": true,
    "channel": 6,
    "max_connections": 4,
    "sta": {
      "enabled": true,
      "ssid": "Office-WiFi",
      "password": "<wifi-sta-password>"
    }
  }
}
```

#### Validation and Preservation Rules

- `enabled` is not boolean: `400`, with `error="enabled must be boolean"`.
- `sta.enabled` is not boolean: `400`, with `error="sta.enabled must be boolean"`.
- Soft-AP / desired-state save failure or Wi-Fi start/stop failure: `500`.
- Other fields have no uniform type or range rejection; clients should strictly send the types shown in the table.
- An empty Soft-AP password does not clear the old password; send a non-empty new password to change it.
- The Soft-AP SSID is a read-only derived value. It is normally generated from the Gateway ID in `global_conf.json` as `GD6-{UPPERCASE_GATEWAY_ID}` and falls back to `LGW-Config` only when the Gateway ID is missing or invalid. The legacy top-level `ssid` field is accepted but ignored and cannot change the Soft-AP SSID.
- Before writing to disk, Soft-AP SET silently truncates only the password to 64 bytes, without returning `400`. This is a byte limit, not a Unicode character count. An oversized UTF-8 value may be cut in the middle of a multibyte character, so clients must limit the encoded length.
- Soft-AP / STA SSID and password are truncated at 32 / 64 bytes on desired-state commit (`WIFI_DESIRED_SSID_CAP` / `WIFI_DESIRED_PASSWORD_CAP`, including NUL). GET and runtime use the same limits. Clients should apply safe 32/64-byte limits to both Soft-AP and STA values.
- `sta` is a field-level merge object (see `docs/adr/0001-wifi-sta-field-merge.md`). When a request contains `sta`, only an explicit `enabled` and non-empty `ssid`/`password` values are overwritten. An omitted or empty `ssid`/`password` keeps the stored STA credentials; an omitted `enabled` keeps the stored STA-enabled flag. After the merge: if STA is enabled and the stored SSID is non-empty, association starts immediately; otherwise it does not associate. A defer of about 500 ms happens only when this change would tear down the current Soft-AP association (Soft-AP parameters change while the radio stays on and Soft-AP is started, or the radio is turned off and Soft-AP is started).
- To disable STA while keeping credentials, send `sta.enabled=false`. To turn off the Wi-Fi radio shared by Soft-AP and STA, send the top-level `enabled=false`. There is no "STA enabled but do not associate" operator, and an empty string cannot forget credentials. Clearing credentials requires a factory reset or overwriting with a new non-empty SSID.
- Clients may send only the fields they intend to change. For example, to turn STA on: `{"sta":{"enabled":true}}` (associate using stored credentials); to change the network without touching the enable flag: `{"sta":{"ssid":"<ssid>","password":"<password>"}}`. The password may be omitted to reuse the stored password, but only after confirming that the device already has the correct value. A non-empty `ssid` must still be at most 32 bytes.

#### Successful Response

```json
{
  "request_id": "set-wifi-001",
  "domain": "wifi",
  "code": 200,
  "data": {
    "applied": true
  },
  "error": null
}
```

#### Runtime Side Effects

`wifi.set` writes the whole Wi-Fi desired state once (radio, Soft-AP parameters, STA enable, STA credentials). STA-only changes and turning the radio on execute promptly. A defer of about 500 ms happens only when this change would tear down the current Soft-AP association.

`code=200` and `applied=true` mean the desired state is persisted and execution has started or been scheduled. They do not mean STA has associated. Persist or schedule failure returns a non-200 status. Clients must still confirm association with a later GET or status.

### 5.3 lora

#### GET Response Fields

```json
{
  "request_id": "get-lora-001",
  "domain": "lora",
  "code": 200,
  "data": {
    "gateway_id": "5a53012a00000288",
    "server_address": "thinklink.manthink.cn",
    "region": "AS923",
    "serv_port_up": 1770,
    "serv_port_down": 1770,
    "keepalive_interval": 10,
    "stat_interval": 30,
    "push_timeout_ms": 100,
    "beacon_period": 0,
    "beacon_freq_hz": 869525000,
    "beacon_datarate": 9,
    "beacon_bw_hz": 125000,
    "beacon_power": 14,
    "beacon_infodesc": 0,
    "chan_Lora_std": {
      "enable": true,
      "radio": 1,
      "if": -200000,
      "bandwidth": 250000,
      "spread_factor": 7
    },
    "chan_freqs": [923200000, 923400000, 923600000, 923800000, 924000000, 924200000, 924400000, 924600000],
    "chan_radios": [0, 0, 0, 0, 1, 1, 1, 1],
    "uplink_driver": "pktfwd"
  },
  "error": null
}
```

`gateway_id`, `region`, and `chan_radios` are GET-only. `chan_freqs` contains the eight absolute Multi-SF center frequencies calculated from each `radio_N.freq + chan_multiSF_N.if`. GET returns the complete configured `chan_Lora_std` object, which may include implementation-preserved members in addition to the commonly used fields listed here.

#### Writable SET Fields

| Field | Type | Rules |
| --- | --- | --- |
| `server_address` | string | Optional; replaces `gateway_conf.server_address` |
| `serv_port_up`, `serv_port_down` | number | Optional; the current RPC performs no range validation |
| `keepalive_interval`, `stat_interval`, `push_timeout_ms` | number | Optional; the current RPC performs no range validation |
| `beacon_period`, `beacon_freq_hz`, `beacon_datarate`, `beacon_bw_hz`, `beacon_power`, `beacon_infodesc` | number | Optional; the current RPC performs no range validation |
| `chan_Lora_std.enable` | boolean | Optional |
| `chan_Lora_std.radio`, `if`, `bandwidth`, `spread_factor` | number | Optional; directly replace the corresponding fields |
| `chan_freqs` | number[8] | Optional; must contain exactly eight elements and satisfy the RF layout constraints |
| `uplink_driver` | string | Optional; must be `pktfwd` or `station` |
| `restart` | boolean | SET-only; defaults to `true` when absent and controls packet-forwarder hot restart |

`gateway_id`, `region`, and `chan_radios` are not implemented by SET and are ignored if sent.

```json
{
  "request_id": "set-lora-001",
  "auth": "<device-login-password>",
  "op": "set",
  "domain": "lora",
  "data": {
    "server_address": "thinklink.manthink.cn",
    "serv_port_up": 1770,
    "serv_port_down": 1770,
    "chan_freqs": [923200000, 923400000, 923600000, 923800000, 924000000, 924200000, 924400000, 924600000],
    "uplink_driver": "pktfwd",
    "restart": true
  }
}
```

#### Validation and Preservation Rules

- `uplink_driver` is not `pktfwd` or `station`: `400`.
- `chan_freqs` does not contain exactly eight values: `400`.
- Target frequencies assigned to the same radio must span no more than 800 kHz.
- The firmware selects a 100 kHz-aligned center frequency for each radio. Every channel IF must fall within ±400 kHz; no feasible center or an out-of-range IF returns `400`.
- Missing Multi-SF channels in the original configuration, a radio index other than 0 or 1, an invalid configuration shape, or a write failure returns `500`.
- Outside the branches above, numeric types and business ranges are not uniformly and strictly validated; missing fields retain the original configuration.

#### Successful Response

```json
{
  "request_id": "set-lora-001",
  "domain": "lora",
  "code": 200,
  "data": {
    "applied": true,
    "restart_scheduled": true
  },
  "error": null
}
```

When `uplink_driver` changes, the response instead includes `"reboot_required": true`.

#### Runtime Side Effects

- `uplink_driver` changes: after saving, schedule a full cold restart about 1.5 seconds later without also scheduling a packet-forwarder hot restart.
- The driver does not change, `restart` is absent or `true`, and the packet forwarder is running: asynchronously schedule a LoRa packet-forwarder hot restart.
- `restart=false` or the packet forwarder is not running: save only; the response contains `restart_scheduled=false` and may include a `note`.

### 5.4 cellular

#### GET Response Fields

```json
{
  "request_id": "get-cellular-001",
  "domain": "cellular",
  "code": 200,
  "data": {
    "enabled": true,
    "apn": "cmnet",
    "username": "",
    "password_set": false,
    "pin_set": false,
    "priority": "backup"
  },
  "error": null
}
```

GET does not return plaintext `password` or `pin`; it returns only `password_set` and `pin_set`.

#### Writable SET Fields

| Field | Type | Rules |
| --- | --- | --- |
| `enabled` | boolean | Optional; the current RPC performs no strict type checking |
| `apn` | string | Optional; an empty string is allowed |
| `username` | string | Optional; an empty string is allowed |
| `password` | string | SET-only; updated only by a non-empty value; missing or empty retains the old value |
| `pin` | string | SET-only; updated only by a non-empty value; missing or empty retains the old value |
| `priority` | string | `primary` or `4g` selects 4G as primary; any other string is converted to `backup` without an error |

`password_set` and `pin_set` are GET-only.

```json
{
  "request_id": "set-cellular-001",
  "auth": "<device-login-password>",
  "op": "set",
  "domain": "cellular",
  "data": {
    "enabled": true,
    "apn": "cmnet",
    "priority": "backup"
  }
}
```

#### Validation and Preservation Rules

This domain has no explicit field-value rejection branch; a configuration-save failure returns `500`. Clients must use the types shown in the table and note that an invalid `priority` string is silently converted to `backup`.

#### Successful Response

```json
{
  "request_id": "set-cellular-001",
  "domain": "cellular",
  "code": 200,
  "data": {
    "applied": true
  },
  "error": null
}
```

#### Runtime Side Effects

Link priority is updated immediately. Changing `enabled` from off to on initializes 4G; changing it from on to off deinitializes 4G. Changing the APN while remaining enabled causes deinitialization followed by initialization. Changing only the username, password, or PIN does not trigger a reconnect in this call. Ethernet/4G netif references are refreshed at the end.

### 5.5 mqtt_bridge

#### GET Response Fields

```json
{
  "request_id": "get-mqtt-bridge-001",
  "domain": "mqtt_bridge",
  "code": 200,
  "data": {
    "enabled": false,
    "broker_uri": "mqtt://thinklink.manthink.cn:1883",
    "client_id": "",
    "username": "",
    "password_set": false,
    "qos_up": 0,
    "qos_dn": 0,
    "keepalive": 60,
    "clean_session": true,
    "tls": {
      "use_bundle": true,
      "client_auth": false,
      "ca_present": false,
      "cert_present": false,
      "key_present": false
    },
    "local_port_up": 1700,
    "local_port_dn": 1701
  },
  "error": null
}
```

`password_set`, `tls.ca_present`, `tls.cert_present`, and `tls.key_present` are GET-only status fields and do not expose credential contents.

#### Writable SET Fields

| Field | Type | Rules |
| --- | --- | --- |
| `enabled`, `clean_session` | boolean | Optional; the current RPC performs no strict type checking |
| `broker_uri` | string | Optional; an empty string may overwrite the value; `char[160]` stores at most 159 bytes |
| `client_id`, `username` | string | Optional; an empty string may overwrite the value; each is `char[64]` and stores at most 63 bytes |
| `password` | string | SET-only; updated only by a non-empty value, while an empty string retains the old password; `char[64]` stores at most 63 bytes |
| `qos_up`, `qos_dn` | number | Accept only numeric `0` or `1`; other values silently retain the old value |
| `keepalive` | number | Accept only 5–3600; other values silently retain the old value |
| `tls.use_bundle`, `tls.client_auth` | boolean | Optional; the current RPC performs no strict type checking |
| `local_port_up`, `local_port_dn` | number | Accept only 1–65535; other values silently retain the old value |

```json
{
  "request_id": "set-mqtt-bridge-001",
  "auth": "<device-login-password>",
  "op": "set",
  "domain": "mqtt_bridge",
  "data": {
    "enabled": true,
    "broker_uri": "mqtt://192.168.1.10:1883",
    "qos_up": 1,
    "qos_dn": 1,
    "keepalive": 60,
    "clean_session": true,
    "tls": {
      "use_bundle": true,
      "client_auth": false
    },
    "local_port_up": 1700,
    "local_port_dn": 1701
  }
}
```

#### Validation and Preservation Rules

An invalid numeric range does not return `400`; it silently retains the old value. Oversized strings in the four fixed buffers also do not return `400`: `broker_uri` is silently truncated to 159 bytes, while `client_id`, `username`, and `password` are silently truncated to 63 bytes. The byte limits also apply to UTF-8, and truncation may split a multibyte character. Clients must limit the encoded length in advance. A configuration-save failure returns `500`. Credential files are not written through this RPC. Remote Config's own broker, Client ID, credentials, and TLS settings are completely independent of the MQTT bridge configuration here.

#### Successful Response

```json
{
  "request_id": "set-mqtt-bridge-001",
  "domain": "mqtt_bridge",
  "code": 200,
  "data": {
    "applied": true,
    "pkt_fwd_restart": true
  },
  "error": null
}
```

#### Runtime Side Effects

After a successful save, `mqtt_bridge_apply_config()` is called immediately to reconfigure the bridge. If `enabled` or either local UDP port changes while the packet forwarder is running, a packet-forwarder hot restart is scheduled; otherwise, `pkt_fwd_restart=false`.

### 5.6 station

#### GET Response Fields

```json
{
  "request_id": "get-station-001",
  "domain": "station",
  "code": 200,
  "data": {
    "effective_mode": "direct",
    "tc": {
      "uri": "wss://lns.example.com/router",
      "trust_set": true,
      "crt_set": false,
      "key_set": false,
      "auth": "server"
    },
    "cups": {
      "uri": "",
      "trust_set": false,
      "crt_set": false,
      "key_set": false,
      "auth": "none"
    }
  },
  "error": null
}
```

`effective_mode` is derived only from whether `cups.uri` is non-empty: non-empty means `cups`, otherwise it is `direct`. Both `tc` and `cups` return `uri`, `trust_set`, `crt_set`, `key_set`, and `auth`; trust data, certificates, and private-key contents are never returned.

The complete dotted names are `tc.uri`, `tc.trust_set`, `tc.crt_set`, `tc.key_set`, `tc.auth`, `cups.uri`, `cups.trust_set`, `cups.crt_set`, `cups.key_set`, and `cups.auth`.

The `auth` derivation rules are: no trust means `none`; trust and a key but no certificate means `token`; trust without both certificate and key means `server`; and trust, certificate, and key together mean `cert`.

#### Writable SET Fields

| Field | Type | Rules |
| --- | --- | --- |
| `tc.uri` | string | A non-empty value must start with `wss://` |
| `tc.trust`, `tc.crt`, `tc.key` | string | Non-empty trust/certificate values must contain `-----BEGIN`; the key currently has no PEM-marker check |
| `cups.uri` | string | A non-empty value must start with `https://` |
| `cups.trust`, `cups.crt`, `cups.key` | string | Same rules as TC |

Every field is optional: missing means unchanged; an empty string deletes the corresponding `/spiffs/{tc|cups}.{uri|trust|crt|key}` file; and a non-empty value overwrites it. SET validation allows up to 8192 bytes per field. `trust_set`, `crt_set`, `key_set`, `auth`, and `effective_mode` are GET-only.

> **URI readback limitation:** Although SET allows `tc.uri` and `cups.uri` to be up to 8192 bytes, GET's `station_read_uri()` uses a 256-byte buffer. It reads and returns only the first 255 bytes, then trims trailing whitespace from that portion. Excess data may remain in the file but does not appear in the GET response; `effective_mode` is also determined only by whether this truncated readback is non-empty. To keep writes, runtime use, and GET readback consistent, clients should strictly limit TC/CUPS URIs to 255 UTF-8 bytes. The 8192-byte SET validation limit still applies to trust, certificate, and key values.

```json
{
  "request_id": "set-station-001",
  "auth": "<device-login-password>",
  "op": "set",
  "domain": "station",
  "data": {
    "tc": {
      "uri": "wss://lns.example.com/router"
    },
    "cups": {
      "uri": "https://cups.example.com/update-info"
    }
  }
}
```

#### Validation and Preservation Rules

- TC/CUPS URI scheme mismatch: `400`, with `error="uri scheme mismatch (need wss:// for tc, https:// for cups)"`.
- Any field exceeds 8 KB: `400`.
- The 256-byte GET buffer does not cause SET of a 256–8192-byte URI to fail. Instead, a later GET returns only the first 255 bytes; the firmware reports no truncation error.
- A non-empty trust/certificate value lacks a PEM BEGIN marker: `400`.
- File-write failure: `500`.
- All fields in the current request are validated before writing, so a validation error does not cause a partial write. Actual multi-file writes are not an atomic transaction; if I/O fails partway through, earlier files may already have been written.

#### Successful Response

```json
{
  "request_id": "set-station-001",
  "domain": "station",
  "code": 200,
  "data": {
    "applied": true,
    "effective_mode": "cups",
    "note": "restart station to apply"
  },
  "error": null
}
```

#### Runtime Side Effects

This call only writes credential files and does not actively restart station. When station is the current uplink driver, it returns `restart station to apply`; otherwise, it returns `saved; applies when station becomes the active driver`.

### 5.7 Read-Only Status Domains

The following domains support only `op=get`. Using `op=set` enters `config_rpc_set()` and returns `404 unknown domain`.

| Domain | Corresponding REST Endpoint | Returned Content |
| --- | --- | --- |
| `status` | `GET /api/status` | Aggregate `system`, `ethernet`, `wifi_ap`, `lora`, and `spiffs` status |
| `cellular_status` | `GET /api/cellular/status` | Modem, SIM, registration, signal, identity, APN, PPP, and IP status |
| `mqtt_bridge_status` | `GET /api/mqtt_bridge/status` | Bridge connection state, broker, counters, and most recent transmit/receive times |

The MQTT success response `data` and the corresponding REST response body are produced by the same `config_rpc` builder. Dynamic values may differ between two independent requests, but their field sets, JSON types, and generation rules are identical. `/api/remote_config/status` is not an MQTT RPC domain.

## 6. Status Codes, Errors, and No-Response Scenarios

| code | Meaning | Typical Sources |
| --- | --- | --- |
| `200` | Success | Successful read, save, or restart |
| `400` | Invalid request or field | `invalid json`, `missing domain`, `Invalid JSON`, field-validation failure, or `unknown type` |
| `401` | Device-password authentication failure | `unauthorized` |
| `404` | Unknown operation or configuration domain | `unknown op` or `unknown domain` |
| `500` | Read, write, hardware, or restart failure | Configuration parse/save failure, Ethernet operation-lock failure, or SX1302/packet-forwarder failure |

Error responses always set `data` to `null`, while `error` contains source-defined error text. Some domain-internal failures initially create objects containing fields such as `applied=false`, but the envelope layer ultimately extracts only their `error` string. MQTT callers should therefore not expect these extended fields to remain in error `data`.

The following conditions produce no protocol error response. Callers can diagnose them only through timeouts, device logs, and Remote Config status:

- The MQTT message is fragmented, meaning `current_data_offset != 0` or `total_data_len != data_len`.
- The payload exceeds 4096 bytes.
- The request queue with a depth of 6 is full.
- Memory allocation for the message buffer fails.
- The broker disconnects after the response is generated, causing the response to be dropped immediately.
- Extreme memory pressure prevents creation of the response object or serialized string.

## 7. Runtime Side Effects and Timing

| Operation | Persistence / Side Effects | Timing and Notes |
| --- | --- | --- |
| `ethernet.set` | Writes `/spiffs/eth_config.json`; may switch W5500 power | Power switching runs synchronously before response generation; failure returns `500` |
| `wifi.set` | Writes the whole Wi-Fi desired state once; may start or stop the radio and reconfigure Soft-AP / STA | STA-only changes and turning the radio on execute promptly; a defer of about 500 ms happens only when this change would tear down the current Soft-AP association; `200` means persisted and scheduled, not that STA has associated |
| `cellular.set` | Saves 4G configuration and updates routing priority | Start/stop or an APN change while enabled synchronously triggers deinitialization/initialization |
| `mqtt_bridge.set` | Saves and immediately reconfigures the independent MQTT bridge | An enabled/UDP-port change may asynchronously schedule a packet-forwarder hot restart |
| `lora.set` | Writes `global_conf.json` | When the driver is unchanged, an asynchronous hot restart is scheduled by default; `restart=false` disables it |
| `lora.set` changes `uplink_driver` | Writes configuration and schedules a full cold restart | Calls `esp_restart()` about 1.5 seconds after the response; resending repeats the side effect |
| `station.set` | Writes multiple TC/CUPS files | Does not automatically restart station; multi-file writes are not atomic |
| `restart`/`lora` | Synchronously stops, waits up to about 30 seconds, resets SX1302, and starts | The worker cannot process later requests during this period |
| `restart`/`system` | Cold-restarts after the response | Calls `esp_restart()` about 800 ms after publish is invoked; MQTT publish is asynchronous and does not prove broker receipt |

## 8. mosquitto Integration Procedure

### 8.1 Prepare Variables and Subscribe to Responses

The following commands expand the current repository's default topics. Placeholder variables prevent device and broker passwords from being written to the repository. Replace them with real values only in a local PowerShell session, and do not commit substituted commands, history, or scripts.

```powershell
$brokerHost = '192.168.1.10'
$brokerPort = 1883
$brokerUser = '<broker-username>'
$brokerPassword = '<broker-password>'
$useBrokerAuth = $true
$gatewayId = '5a53012a00000288'
$devicePassword = '<device-login-password>'
$requestTopic = "/gd6/default/cfg/req/$gatewayId"
$responseTopic = "/gd6/default/cfg/resp/$gatewayId"

function Publish-RemoteConfig {
    param([Parameter(Mandatory)][hashtable]$Request)

    # -Compress produces one-line JSON; ConvertTo-Json correctly escapes quotes, backslashes, and control characters in passwords and strings.
    $payload = $Request | ConvertTo-Json -Depth 8 -Compress
    $oldOutputEncoding = $global:OutputEncoding
    try {
        # Native pipelines in Windows PowerShell 5.1 read the global OutputEncoding; temporarily use UTF-8 without a BOM.
        $global:OutputEncoding = New-Object System.Text.UTF8Encoding($false)
        if ($useBrokerAuth) {
            $payload | & mosquitto_pub -h $brokerHost -p $brokerPort -u $brokerUser -P $brokerPassword -t $requestTopic -q 1 -s
        } else {
            $payload | & mosquitto_pub -h $brokerHost -p $brokerPort -t $requestTopic -q 1 -s
        }
        $publishExitCode = $LASTEXITCODE
        if ($publishExitCode -ne 0) {
            throw "mosquitto_pub failed with exit code: $publishExitCode"
        }
    } finally {
        $global:OutputEncoding = $oldOutputEncoding
    }
}
```

The complete subscription command for an authenticated broker is shown first; use the second command for a broker without authentication. Run only the command appropriate for the environment:

```powershell
# Broker requires a username and password
mosquitto_sub -h $brokerHost -p $brokerPort -u $brokerUser -P $brokerPassword -t $responseTopic -q 1 -v

# Broker does not require authentication
mosquitto_sub -h $brokerHost -p $brokerPort -t $responseTopic -q 1 -v
```

> **Broker credential exposure risk:** `-P $brokerPassword` places the broker password on the native process command line, where same-host process-inspection tools, audit software, or command history may capture it. A long-running `mosquitto_sub` creates an especially long exposure window. Integration testing must use a dedicated, short-lived, least-privilege ACL account that can access only this device's request and response topics; revoke or rotate it immediately afterward. If the deployed mosquitto version and platform support password files, protected environments, or another credential source that does not enter the process command line, prefer the safer method documented by that version.

Keep the subscription running in one PowerShell window. In a second window, paste the variables and `Publish-RemoteConfig` definition again, then publish. Every later example first constructs a hashtable and uses `ConvertTo-Json -Depth 8 -Compress` to produce a one-line payload, rather than concatenating `$devicePassword` directly into JSON. The helper uses `mosquitto_pub -s` to read the message from stdin, avoiding the legacy Windows PowerShell 5.1 native-argument behavior that strips JSON quotes. A PowerShell pipeline normally appends a newline to the payload; this is valid surrounding JSON whitespace and does not change the message. Native pipelines in Windows PowerShell 5.1 actually read the global encoding variable, so the helper must temporarily modify `$global:OutputEncoding`. The `finally` block restores the previous global value whether publication succeeds or fails. During publication, do not run another task in the same PowerShell process that depends on a different native stdin encoding. A non-zero native-process exit code is converted to a PowerShell exception, and callers must not treat that publication as successful.

### 8.2 GET for All Nine Domains

```powershell
Publish-RemoteConfig @{ request_id = 'get-ethernet-001'; auth = $devicePassword; op = 'get'; domain = 'ethernet'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-wifi-001'; auth = $devicePassword; op = 'get'; domain = 'wifi'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-lora-001'; auth = $devicePassword; op = 'get'; domain = 'lora'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-cellular-001'; auth = $devicePassword; op = 'get'; domain = 'cellular'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-mqtt-bridge-001'; auth = $devicePassword; op = 'get'; domain = 'mqtt_bridge'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-station-001'; auth = $devicePassword; op = 'get'; domain = 'station'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-status-001'; auth = $devicePassword; op = 'get'; domain = 'status'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-cellular-status-001'; auth = $devicePassword; op = 'get'; domain = 'cellular_status'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-mqtt-bridge-status-001'; auth = $devicePassword; op = 'get'; domain = 'mqtt_bridge_status'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-wireguard-001'; auth = $devicePassword; op = 'get'; domain = 'wireguard'; data = @{} }
Publish-RemoteConfig @{ request_id = 'get-wireguard-status-001'; auth = $devicePassword; op = 'get'; domain = 'wireguard_status'; data = @{} }
```

> **WireGuard domains**:
> - `domain: "wireguard"` supports `get` and `set`, persisted in `/spiffs/wireguard_config.json`, and hot-applies without rebooting. `get` never returns plaintext `private_key` or `peer.preshared_key`; instead it returns `private_key_set`, derived `public_key`, and `peer.preshared_key_set`. On `set`, omitted or empty secret strings preserve existing secrets, while `peer.clear_preshared_key: true` (or `peer.preshared_key: null`) clears a saved PSK. `peer.allowed_ips` accepts 1–8 IPv4 CIDRs (including `0.0.0.0/0` for full-tunnel mode).
> - `domain: "wireguard_status"` is read-only (`set` returns `404`) and reports `enabled`, `state`, `peer_up`, `time_synced`, `interface_ip`, `public_key`, `endpoint`, `endpoint_ip`, `uplink`, `routing_mode`, `last_handshake_epoch`, `last_handshake_age_s`, `uptime_s`, `tx_bytes`, `rx_bytes`, `tx_packets`, `rx_packets`, `handshake_count`, and `last_error`.

### 8.3 Representative SET for All Six Configuration Domains

Confirm the target values on the test device first, especially network, broker, and uplink-driver settings. The following examples use minimal representative changes but still write device configuration.

```powershell
Publish-RemoteConfig @{ request_id = 'set-ethernet-001'; auth = $devicePassword; op = 'set'; domain = 'ethernet'; data = @{ is_dhcp = $true; power_on = $true } }
Publish-RemoteConfig @{ request_id = 'set-wifi-001'; auth = $devicePassword; op = 'set'; domain = 'wifi'; data = @{ enabled = $true; channel = 6; max_connections = 4 } }
Publish-RemoteConfig @{ request_id = 'set-lora-001'; auth = $devicePassword; op = 'set'; domain = 'lora'; data = @{ server_address = 'thinklink.manthink.cn'; restart = $false } }
Publish-RemoteConfig @{ request_id = 'set-cellular-001'; auth = $devicePassword; op = 'set'; domain = 'cellular'; data = @{ enabled = $true; apn = 'cmnet'; priority = 'backup' } }
Publish-RemoteConfig @{ request_id = 'set-mqtt-bridge-001'; auth = $devicePassword; op = 'set'; domain = 'mqtt_bridge'; data = @{ enabled = $false; qos_up = 0; qos_dn = 0; local_port_up = 1700; local_port_dn = 1701 } }
Publish-RemoteConfig @{ request_id = 'set-station-001'; auth = $devicePassword; op = 'set'; domain = 'station'; data = @{ tc = @{ uri = 'wss://lns.example.com/router' } } }
```

### 8.4 Failure Scenarios

```powershell
Publish-RemoteConfig @{ request_id = 'bad-auth-001'; auth = 'definitely-wrong'; op = 'get'; domain = 'ethernet'; data = @{} }
Publish-RemoteConfig @{ request_id = 'unknown-op-001'; auth = $devicePassword; op = 'inspect'; domain = 'ethernet'; data = @{} }
Publish-RemoteConfig @{ request_id = 'unknown-domain-001'; auth = $devicePassword; op = 'get'; domain = 'unknown'; data = @{} }
```

The expected results are `401 unauthorized`, `404 unknown op`, and `404 unknown domain`, respectively. Use a different `request_id` for every test and configure a client timeout for no-response scenarios.

### 8.5 Dangerous Restart Commands

> **Warning: The following commands have real side effects and may be run only, individually, on an approved test device.** A LoRa restart interrupts the packet forwarder and may block for about 30 seconds. A system restart cold-restarts the entire device about 800 ms after response publication. Do not run these commands in batches and do not retry them automatically.

```powershell
Publish-RemoteConfig @{ request_id = 'restart-lora-001'; auth = $devicePassword; op = 'restart'; domain = 'ignored'; data = @{ type = 'lora' } }
```

> **Final warning: The next command restarts the entire GD6.**

```powershell
Publish-RemoteConfig @{ request_id = 'restart-system-001'; auth = $devicePassword; op = 'restart'; domain = 'ignored'; data = @{ type = 'system' } }
```

## 9. Security and Implementation Limitations

- `auth` is the device's web login password; `remote_config.password` is the broker password; and `mqtt_bridge.password` belongs to another independent MQTT client. The three are not interchangeable.
- Production environments should use `mqtts://`, a trusted CA, mTLS where required, and restricted ACLs for request and response topics; permission to publish on the response topic also carries proactive status messages. TLS protects transport only and does not replace device-password authentication.
- The firmware does not validate the actual topic string on which a request arrived; it only subscribes to the configured request topic. Broker ACLs should block unauthorized publishers.
- `request_id` provides no deduplication. Subscribers must use `request_id` to distinguish `periodic-status` from ordinary RPC responses. Before retrying `set` or `restart` after a server timeout, evaluate the effect of repeating its side effects.
- Requests accept only a payload delivered completely in a single MQTT event. Fragmented messages are silently discarded even when their total length is no more than 4096 bytes.
- Domains differ in the strictness of type and range validation. Clients must not depend on invalid values being rejected uniformly. Send the field types documented here and perform a GET readback after SET.
- RPC responses and periodic status messages both use an asynchronous publish API. RPC responses check whether the broker is connected before the call, while periodic status also validates the expected connection generation. The code does not inspect the message ID, PUBACK, or publish return value. `tx_response_count` therefore does not prove broker acknowledgement.
- The worker processes requests serially. A long LoRa restart blocks later queued requests, and new requests receive no response after the queue becomes full.
- Credential GET returns only presence indicators. Do not store real passwords or certificate private keys in logs, test payloads, or repository files.

## 10. Source Mapping

| Protocol Content | Current Source of Truth |
| --- | --- |
| Fixed envelope, connection trigger, 60-second scheduling, and disconnect semantics for periodic aggregate status | `build_periodic_status_message()`, `worker_task()`, and `mqtt_event_handler()` in `src/remote_config.c` |
| Default topics, queue depth, and payload limit | `TOPIC_REQ_FMT`, `TOPIC_RESP_FMT`, `RC_QUEUE_DEPTH`, and `RC_MAX_PAYLOAD` in `src/remote_config.c` |
| Response publication, request envelope, authentication, operations, status codes, and restart responses | `publish_response()` and `handle_request()` in `src/remote_config.c` |
| MQTT fragmentation, oversized messages, memory failures, and queue drops | `mqtt_event_handler()` in `src/remote_config.c` |
| Client ID, network timing, QoS/TLS, and response retain | `start_mqtt()` and `publish_response()` in `src/remote_config.c` |
| Gateway ID, default username, and topic expansion | `load_gateway_id()` and `remote_config_start()` in `src/remote_config.c` |
| Channel settings fields and defaults | `src/remote_config_settings.h`, `src/remote_config_settings.c`, and `data/remote_config.json` |
| `restart` behavior | `src/config_rpc.c:239-263` and `src/config_rpc.h` |
| Fields, validation, persistence, and side effects for the six writable configuration domains and three read-only status domains | `src/config_rpc.c:268-1500` |
| Domain dispatch and missing/unknown domain handling | `src/config_rpc.c:1505-1548` |
| Wi-Fi desired-state commit, buffer limits, and apply plan | `wifi_desired_commit()` in `src/wifi_desired.c` and capacity macros in `src/wifi_desired.h` |
| Soft-AP / radio / STA execution (including deferred restart) | `wifi_desired_execute()` in `src/wifi_ap.c` |
| MQTT bridge fixed-string buffer capacities | `src/mqtt_bridge_config.h:25-38` and `src/config_rpc.c:892-935` |
| Difference between Station's 256-byte GET URI buffer and 8192-byte SET validation | `src/config_rpc.c:966-1032` |
| Current Gateway ID and LoRa example values | `data/global_conf.json` |
| Current Ethernet, Wi-Fi, Cellular, and MQTT bridge example defaults | `data/eth_config.json`, `data/wifi_ap.json`, `data/cellular_config.json`, and `data/mqtt_bridge_config.json` |

For integration acceptance, use the sequence “subscribe to responses → GET all nine domains → SET selected fields → GET readback → error cases.” Run dangerous restart cases individually and last, then confirm recovery through serial logs and the application link.
