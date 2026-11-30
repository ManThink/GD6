# GD6 MQTT Remote Config 完整联调协议

[简体中文](./mqtt-remote-config-protocol.md) | [English](./mqtt-remote-config-protocol.en.md) | [返回项目导航 / Project navigation](../README.md)

> 本文描述当前仓库实现，不是与实现无关的抽象规范。服务端、MQTT 客户端和测试用例应以本文对应的当前源码行为为准；固件升级后应重新核对源码。

## 1. 协议概述

GD6 使用一个独立的 MQTT 客户端提供远程配置 RPC。该客户端与 `mqtt_bridge` 完全隔离，拥有独立的开关、broker、凭据、Client ID、TLS 材料和 Topic。Remote Config 除请求响应外还会主动发布周期综合状态。远程配置通道收到请求后，由深度为 6 的队列交给专用 worker，先校验设备登录密码，再调用共享的 `config_rpc` 配置核心并发布响应。

- 消息编码：UTF-8 JSON。
- 操作：`get`、`set`、`restart`。
- 配置域：`ethernet`、`wifi`、`lora`、`cellular`、`mqtt_bridge`、`station`、`ntp`、`wireguard`（以及只读状态域 `status`、`cellular_status`、`mqtt_bridge_status`、`wireguard_status`）。
- 最大请求 payload：4096 bytes。
- 请求、RPC 响应与主动状态使用配置项 `qos`；响应和主动状态的 retain 固定为 `0`。
- `config_rpc` 也由 Web REST API 复用，但本文只定义 MQTT Remote Config 通道。

当前实现不提供请求去重、幂等保护、事务、重试、严格响应顺序或最终送达保证。调用方应使用唯一 `request_id` 做本地关联和超时管理。

## 2. MQTT 通道配置

配置从 `/spiffs/remote_config.json` 的 `remote_config` 对象读取。文件缺失或字段无效时使用源码默认值。当前仓库 `data/remote_config.json` 与源码默认值一致，通道默认关闭，且 broker 为空。

| 字段 | 含义 | 当前默认值与规则 |
| --- | --- | --- |
| `enabled` | 是否启用独立 Remote Config 客户端 | `false`；关闭时只加载配置，不启动 worker/MQTT |
| `broker_uri` | broker URI | `""`；支持 `mqtt://`、`mqtts://`，代码也把 `wss://` 识别为 TLS；为空时 MQTT 拒绝启动 |
| `client_id` | 独立 MQTT Client ID | `""`；为空时运行时生成 `{gateway_id}-cfg` |
| `username` | broker 用户名，同时用于默认 Topic 的用户段 | `""`；broker 连接不设置用户名，默认 Topic 使用 `default` |
| `password` | MQTT broker 密码 | `""`；不是请求字段 `auth` 使用的设备密码 |
| `qos` | 订阅请求和发布响应的 QoS | `1`；配置加载只接受 `0` 或 `1`，其他值保留默认值 |
| `keepalive` | MQTT keepalive，秒 | `60`；配置加载接受 5～3600 |
| `clean_session` | 是否使用 clean session | `true` |
| `tls.use_bundle` | TLS 时使用 ESP-IDF CA bundle | `true`；为 `false` 时加载 `/spiffs/remote_cfg_ca.pem`，加载失败则 MQTT 不启动 |
| `tls.client_auth` | 是否启用客户端证书认证 | `false`；为 `true` 时加载 `/spiffs/remote_cfg_client.crt` 和 `/spiffs/remote_cfg_client.key`，任一加载失败则 MQTT 不启动 |
| `topic_req` | 请求 Topic 覆盖值 | `""`；非空时完全覆盖默认模板 |
| `topic_resp` | RPC 响应与主动状态共用的 Topic 覆盖值 | `""`；非空时完全覆盖默认模板 |

运行时固定参数：

| 参数 | 当前值 |
| --- | --- |
| 默认 Client ID | `{gateway_id}-cfg` |
| 默认 request Topic | `/gd6/{username_or_default}/cfg/req/{gateway_id}` |
| 默认 response Topic | `/gd6/{username_or_default}/cfg/resp/{gateway_id}` |
| 请求队列深度 | 6 |
| 最大 payload | 4096 bytes |
| 响应和主动状态 retain | 0 |
| 网络重连间隔 | 5000 ms |
| 网络超时 | 10000 ms |

当前仓库 `gateway_ID` 为 `5a53012a00000288`，`username`、`topic_req`、`topic_resp` 均为空，因此默认展开结果是：

```text
client_id: 5a53012a00000288-cfg
request:   /gd6/default/cfg/req/5a53012a00000288
response:  /gd6/default/cfg/resp/5a53012a00000288
```

这只是当前仓库出厂数据的展开示例。联调前必须以设备实际 `gateway_ID`、`username` 和自定义 Topic 配置为准。

## 3. 请求与响应信封

### 3.1 请求信封

```json
{
  "request_id": "req-001",
  "auth": "<device-login-password>",
  "op": "get",
  "domain": "ethernet",
  "data": {}
}
```

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `request_id` | string | 建议必填且每次唯一；string 会原样回传。缺失或非 string 时响应中为 `""` |
| `auth` | string | 必填；由 `auth_verify_password()` 校验，是设备 Web 登录密码，不是 MQTT broker 密码 |
| `op` | string | 必填；支持 `get`、`set`、`restart` |
| `domain` | string | `get`/`set` 必填并参与分发；`restart` 不使用该字段 |
| `data` | JSON value | `get` 通常传 `{}` 且内容被忽略；`set` 传 domain 对象；`restart` 传含 `type` 的对象 |

### 3.2 成功响应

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

### 3.3 失败响应

```json
{
  "request_id": "req-001",
  "code": 401,
  "data": null,
  "error": "unauthorized"
}
```

响应总是尝试包含 `request_id`、`code`、`data` 和 `error`。`get`/`set` 进入 domain 分发后，无论成功或 domain 级失败，只要请求带有 string `domain`，响应就包含该 `domain`。鉴权失败、非法顶层 JSON、未知 `op` 和 `restart` 响应可能没有 `domain`。

`request_id` 仅用于关联，固件不会缓存、去重或拒绝重复 ID。重复发布 `set` 或 `restart` 会再次执行其副作用。

## 4. 操作说明

### 4.1 `get`

`op=get` 按 `domain` 读取当前持久化配置和部分运行时状态。六个既有配置 domain 返回持久化配置及部分运行态；三个新增状态 domain 只读取瞬时运行态、不接受 SET。动态字段会随采样时刻变化，但与对应 REST 接口具有同一字段集合、类型和生成规则。`data` 被忽略。成功返回 `code=200`，结果位于响应 `data`。

### 4.2 `set`

`op=set` 会把请求 `data` 序列化后交给对应 domain。所有字段均为可选增量字段，但各 domain 的“缺失、空值、非法类型”处理并不统一，必须遵守第 5 节的具体规则。成功通常返回 `applied=true`，但这不一定表示无需重启，也不等于远端服务已经恢复连接。

### 4.3 `restart`

`restart` 实际只根据 `data.type` 分发。请求中的 `domain` 不参与处理，响应也不会回传 `domain`。支持的 type 只有 `lora` 和 `system`。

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

> **危险操作：** `type=lora` 会同步停止 LoRa packet forwarder、等待旧任务退出、复位 SX1302 并重新启动，最慢可能阻塞约 30 秒。`type=system` 会在发布响应后约 800 ms 执行整机冷重启。两者都不具备去重保护。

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

### 4.4 设备主动周期状态上报

Remote Config MQTT 连接成功后立即向现有 `topic_resp` 发布一次综合状态，之后每 60 秒发布一次。该消息不是客户端 RPC 响应，但复用响应信封、配置项 `qos` 和 `retain=0`。固定信封字段为 `request_id: "periodic-status"`、`domain: "periodic_status"`。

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

外层 `domain: "periodic_status"` 仅用于区分设备主动周期上报，不是可查询的 RPC domain。`data` 仍与 `GET /api/status`、MQTT `op=get, domain=status` 共用 `config_rpc_get("status")` 生成逻辑。状态生成失败时发布 `code: 500`、`data: null` 和具体 `error`；如果信封自身无法序列化，则本次跳过并记录设备日志。

断线期间不缓存、不补发；重连后立即发布最新状态并重新按 60 秒计时。状态生成前和实际 publish 前都会校验连接代数；生成期间若发生断线重连，旧连接消息会被丢弃，下一轮只为新连接立即生成并发布一次最新状态。worker 被耗时 RPC 阻塞并跨过多个周期时只发布一次最新状态，不追赶历史周期。

主动消息不增加 `rx_request_count`、`auth_fail_count`，也不修改 `last_request_ms` 或 `last_op`；调用现有发布入口后计入 `tx_response_count`。`tx_response_count` 仍只表示固件调用了异步 publish，不代表 broker 已通过 PUBACK 确认。

## 5. 配置域参考

### 5.1 ethernet

#### GET 返回字段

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

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `is_dhcp` | boolean | 对应持久化字段 `use_dhcp` |
| `static_ip` | string | 静态 IPv4 地址 |
| `static_netmask` | string | 静态子网掩码 |
| `static_gateway` | string | 静态网关 |
| `static_dns_main` | string | 主 DNS |
| `static_dns_backup` | string | 备用 DNS |
| `power_on` | boolean | W5500 当前配置的供电开关；旧配置缺失时按 `true` |

#### SET 可写字段

上述 7 个字段均可写且可选。当前实现仅严格检查 `power_on` 必须是 boolean；`is_dhcp` 和地址字符串没有格式校验。缺失字段保留旧值；读不到旧配置时使用上例中的默认值。写入使用带备份保护的 `/spiffs/eth_config.json`。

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

#### 校验与保留规则

- `power_on` 存在但不是 boolean：`400`，`error="power_on must be boolean"`。
- 地址字段缺失或不是 string：保留旧值；没有旧值时使用默认值。
- `is_dhcp` 没有独立类型拒绝逻辑，客户端必须发送标准 JSON boolean。
- 配置形状错误、写入失败、Ethernet 操作锁或硬件供电失败返回 `500`。

#### 成功响应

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

#### 运行时副作用

`power_on` 变化时立即更新路由管理器并切换 W5500 供电。静态网络参数只写入配置，当前 `set` 路径不会显式重启 Ethernet 接口。

### 5.2 wifi

#### GET 返回字段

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

`password_set` 与 `sta.password_set` 只表示对应密码是否非空，GET 永不返回密码明文。

#### SET 可写字段

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `enabled` | boolean | 可选；出现时必须是 boolean |
| `ssid` | string | 可选；为向后兼容字段，接受但忽略，不能更新 Soft-AP SSID |
| `password` | string | SET-only；非空时更新 Soft-AP 密码，空串保留旧密码；固定 `char[65]` 缓冲最多保留 64 bytes |
| `channel` | number | 可选；RPC 层直接转为 `uint8_t`，客户端应使用合法 Wi-Fi 信道 |
| `max_connections` | number | 可选；RPC 层直接转为 `uint8_t`，客户端应使用正整数 |
| `sta.enabled` | boolean | STA 对象内字段；出现时必须是 boolean；省略时不改已存 STA 启用 |
| `sta.ssid` | string | 非空时更新持久化 SSID；省略或空串不改已存 SSID，本次重配使用回读值。空串不是禁用 |
| `sta.password` | string | SET-only；省略或空串时文件和本次重配均使用旧密码；不能通过空串清除 |

`password_set` 和 `sta.password_set` 是 GET-only 状态字段，SET 中不会处理。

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

#### 校验与保留规则

- `enabled` 不是 boolean：`400`，`error="enabled must be boolean"`。
- `sta.enabled` 不是 boolean：`400`，`error="sta.enabled must be boolean"`。
- Soft-AP / 期望态保存失败或 Wi-Fi 启停失败：`500`。
- 其他字段没有统一的类型/范围拒绝，客户端应严格发送表中类型。
- Soft-AP 空密码不清除旧密码；如需变更请发送非空新密码。
- Soft-AP SSID 是只读派生值：正常情况下由 `global_conf.json` 的 GatewayID 生成 `GD6-{大写 GatewayID}`，仅 GatewayID 缺失或无效时回退为 `LGW-Config`；旧顶层 `ssid` 字段接受但忽略，不能改变 Soft-AP SSID。
- Soft-AP SET 在写盘前只把密码静默截断为最多 64 bytes，不返回 `400`。这里是 byte 上限，不是 Unicode 字符数；超长 UTF-8 还可能在多字节字符中间截断，客户端必须在 UTF-8 编码后限制长度。
- Soft-AP / STA 的 SSID 与密码在期望态提交时截断为最多 32 / 64 bytes（`WIFI_DESIRED_SSID_CAP` / `WIFI_DESIRED_PASSWORD_CAP` 含 NUL）。GET 与运行时使用同一上限。客户端应对 Soft-AP 和 STA 都采用 32/64-byte 安全上限。
- `sta` 是字段级合并对象（见 `docs/adr/0001-wifi-sta-field-merge.md`）。请求包含 `sta` 时，只覆盖显式的 `enabled` 以及非空的 `ssid`/`password`。省略或空串的 `ssid`/`password` 保留已存 STA 凭据；省略 `enabled` 保留已存 STA 启用。合并后：STA 启用为真且回读 SSID 非空则立刻关联；否则不关联。仅当本次会拆掉当前 Soft-AP 关联（Soft-AP 参数变化且射频保持开且 Soft-AP 已 started，或关掉射频且 Soft-AP 已 started）时才推迟约 500 ms。
- 禁用 STA 但保留凭据：发送 `sta.enabled=false`。关闭 Soft-AP 与 STA 共用的 Wi-Fi 射频：发送顶层 `enabled=false`。不提供「STA 启用为真但先不关联」，也不能用空串忘记凭据；清除凭据只能恢复出厂或写入新的非空 SSID。
- 客户端可以只发送要改的字段。例如只打开 STA：`{"sta":{"enabled":true}}`（用已存凭据关联）；只换网且保持 STA 启用：`{"sta":{"ssid":"<ssid>","password":"<password>"}}`。有意沿用已存密码时可省略 `password`，但必须先确认设备已有正确密码。`ssid` 非空时仍不超过 32 bytes。

#### 成功响应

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

#### 运行时副作用

`wifi.set` 一次写入整份 Wi-Fi 期望态（射频、Soft-AP 参数、STA 启用、STA 凭据）。只改 STA 或打开射频时尽快执行；仅当本次会拆掉当前 Soft-AP 关联时才推迟约 500 ms 再动电台。

`code=200`、`applied=true` 表示期望态已落盘，且执行已启动或已成功调度。它不表示 STA 已经关联。落盘失败或未能调度执行返回非 200。客户端仍须用后续 GET / 状态确认关联结果。

### 5.3 lora

#### GET 返回字段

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

`gateway_id`、`region`、`chan_radios` 是 GET-only。`chan_freqs` 是由各 `radio_N.freq + chan_multiSF_N.if` 计算出的 8 个 Multi-SF 绝对中心频率。`chan_Lora_std` GET 返回配置中的完整对象，除表中常用字段外可能还带有实现保存的其他成员。

#### SET 可写字段

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `server_address` | string | 可选；覆盖 `gateway_conf.server_address` |
| `serv_port_up`、`serv_port_down` | number | 可选；当前 RPC 不做范围检查 |
| `keepalive_interval`、`stat_interval`、`push_timeout_ms` | number | 可选；当前 RPC 不做范围检查 |
| `beacon_period`、`beacon_freq_hz`、`beacon_datarate`、`beacon_bw_hz`、`beacon_power`、`beacon_infodesc` | number | 可选；当前 RPC 不做范围检查 |
| `chan_Lora_std.enable` | boolean | 可选 |
| `chan_Lora_std.radio`、`if`、`bandwidth`、`spread_factor` | number | 可选；直接覆盖对应字段 |
| `chan_freqs` | number[8] | 可选；必须恰好 8 个元素，并满足射频布局约束 |
| `uplink_driver` | string | 可选；只能是 `pktfwd` 或 `station` |
| `restart` | boolean | SET-only；缺失时默认为 `true`，控制 packet forwarder 热重启 |

`gateway_id`、`region`、`chan_radios` 不在 SET 实现中，发送后会被忽略。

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

#### 校验与保留规则

- `uplink_driver` 非 `pktfwd`/`station`：`400`。
- `chan_freqs` 数量不是 8：`400`。
- 同一 radio 的目标频率跨度必须不超过 800 kHz。
- 固件为每个 radio 选择 100 kHz 对齐的中心频率，所有信道 IF 必须落在 ±400 kHz；无可行中心或 IF 越界返回 `400`。
- 原配置缺少 Multi-SF 信道、radio 编号不是 0/1、配置形状错误或写盘失败返回 `500`。
- 除以上分支外，数值类型和业务范围未统一严格校验；缺失字段保留原配置。

#### 成功响应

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

切换 `uplink_driver` 时响应改为包含 `"reboot_required": true`。

#### 运行时副作用

- `uplink_driver` 变化：保存后调度约 1.5 秒后的整机冷重启，不再叠加 packet forwarder 热重启。
- driver 未变化、`restart` 缺失或为 `true`，且 packet forwarder 正在运行：异步调度 LoRa packet forwarder 热重启。
- `restart=false` 或 packet forwarder 未运行：仅保存，响应中 `restart_scheduled=false` 并可能附带 `note`。

### 5.4 cellular

#### GET 返回字段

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

GET 不返回 `password` 或 `pin` 明文，只返回 `password_set`、`pin_set`。

#### SET 可写字段

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `enabled` | boolean | 可选；当前 RPC 不做严格类型检查 |
| `apn` | string | 可选；允许空串 |
| `username` | string | 可选；允许空串 |
| `password` | string | SET-only；仅非空值更新，缺失或空串保留旧值 |
| `pin` | string | SET-only；仅非空值更新，缺失或空串保留旧值 |
| `priority` | string | `primary` 或 `4g` 选择 4G 优先；其他任意 string 都转换为 `backup`，不会报错 |

`password_set`、`pin_set` 是 GET-only。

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

#### 校验与保留规则

当前 domain 没有显式字段值拒绝分支；配置保存失败返回 `500`。客户端必须使用表中类型，并注意错误的 `priority` string 会被静默转换为 `backup`。

#### 成功响应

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

#### 运行时副作用

链路优先级立即更新。`enabled` 从关到开会初始化 4G，从开到关会反初始化；保持启用但 APN 改变时会执行反初始化再初始化。仅修改 username、password 或 PIN 不会在该调用中触发重连。最后刷新 Ethernet/4G netif 引用。

### 5.5 mqtt_bridge

#### GET 返回字段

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

`password_set` 及 `tls.ca_present`、`tls.cert_present`、`tls.key_present` 是 GET-only 状态，不泄露凭据内容。

#### SET 可写字段

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `enabled`、`clean_session` | boolean | 可选；当前 RPC 不做严格类型检查 |
| `broker_uri` | string | 可选；允许空串覆盖；`char[160]` 最多保存 159 bytes |
| `client_id`、`username` | string | 可选；允许空串覆盖；各自为 `char[64]`，最多保存 63 bytes |
| `password` | string | SET-only；仅非空值更新，空串保留旧密码；`char[64]` 最多保存 63 bytes |
| `qos_up`、`qos_dn` | number | 只接受数值 `0`/`1`；其他值静默保留旧值 |
| `keepalive` | number | 只接受 5～3600；其他值静默保留旧值 |
| `tls.use_bundle`、`tls.client_auth` | boolean | 可选；当前 RPC 不做严格类型检查 |
| `local_port_up`、`local_port_dn` | number | 只接受 1～65535；其他值静默保留旧值 |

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

#### 校验与保留规则

数值范围不合法时不是 `400`，而是静默保留旧值。四个固定缓冲字符串超长时也不返回 `400`：`broker_uri` 静默截断到 159 bytes，`client_id`、`username`、`password` 静默截断到 63 bytes。byte 上限对 UTF-8 同样适用，截断可能切断多字节字符，客户端必须预先限制编码后长度。配置保存失败返回 `500`。凭据文件不通过此 RPC 写入。Remote Config 自身的 broker、Client ID、凭据和 TLS 与这里的 MQTT bridge 配置完全独立。

#### 成功响应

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

#### 运行时副作用

保存成功后立即调用 `mqtt_bridge_apply_config()` 重配 bridge。`enabled` 或任一本地 UDP 端口发生变化，且 packet forwarder 正在运行时，会调度 packet forwarder 热重启；否则 `pkt_fwd_restart=false`。

### 5.6 station

#### GET 返回字段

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

`effective_mode` 仅由 `cups.uri` 是否非空推导：非空为 `cups`，否则为 `direct`。`tc`、`cups` 都返回 `uri`、`trust_set`、`crt_set`、`key_set`、`auth`；不会返回 trust、证书或私钥内容。

完整 dotted name 为 `tc.uri`、`tc.trust_set`、`tc.crt_set`、`tc.key_set`、`tc.auth`、`cups.uri`、`cups.trust_set`、`cups.crt_set`、`cups.key_set`、`cups.auth`。

`auth` 推导规则：无 trust 为 `none`；有 trust、无 crt、有 key 为 `token`；有 trust 但 crt/key 未同时存在为 `server`；trust、crt、key 齐全为 `cert`。

#### SET 可写字段

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `tc.uri` | string | 非空时必须以 `wss://` 开头 |
| `tc.trust`、`tc.crt`、`tc.key` | string | trust/crt 非空时必须包含 `-----BEGIN`；key 当前不做 PEM 标记检查 |
| `cups.uri` | string | 非空时必须以 `https://` 开头 |
| `cups.trust`、`cups.crt`、`cups.key` | string | 规则同 TC |

每个字段都可选：缺失表示不变；空串表示删除对应 `/spiffs/{tc|cups}.{uri|trust|crt|key}` 文件；非空表示覆盖。SET 校验允许每个字段最长 8192 bytes。`trust_set`、`crt_set`、`key_set`、`auth` 和 `effective_mode` 是 GET-only。

> **URI 回读限制：** SET 虽允许 `tc.uri`/`cups.uri` 最长 8192 bytes，但 GET 的 `station_read_uri()` 使用 256-byte 缓冲，只读取并返回前 255 bytes，再去除这部分末尾的空白。超出部分仍可能留在文件中，却不会出现在 GET 响应；`effective_mode` 也只根据这段回读结果是否非空判断。为保证写入、运行时使用和 GET 回读一致，客户端应把 TC/CUPS URI 严格限制在 255 UTF-8 bytes 以内；trust、crt、key 仍按 SET 的 8192-byte 校验上限。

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

#### 校验与保留规则

- TC/CUPS URI scheme 不符：`400`，`error="uri scheme mismatch (need wss:// for tc, https:// for cups)"`。
- 任一字段超过 8 KB：`400`。
- 256-byte GET 缓冲不会使 256～8192-byte URI 的 SET 失败，而是导致随后 GET 仅返回前 255 bytes；固件不报告截断错误。
- 非空 trust/crt 缺少 PEM BEGIN 标记：`400`。
- 写文件失败：`500`。
- 写入前先校验本次请求中的全部字段，因此校验错误不会产生部分写入；实际多文件写入不是原子事务，I/O 中途失败时前面的文件可能已经落盘。

#### 成功响应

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

#### 运行时副作用

此调用只写凭据文件，不主动重启 station。当前上行驱动为 station 时返回 `restart station to apply`；否则返回 `saved; applies when station becomes the active driver`。

### 5.7 只读状态 domain

以下 domain 仅支持 `op=get`；使用 `op=set` 会进入 `config_rpc_set()` 并返回 `404 unknown domain`。

| Domain | 对应 REST 接口 | 返回内容 |
| --- | --- | --- |
| `status` | `GET /api/status` | `system`、`ethernet`、`wifi_ap`、`lora`、`spiffs` 综合状态 |
| `cellular_status` | `GET /api/cellular/status` | 模组、SIM、注册、信号、身份、APN、PPP 和 IP 状态 |
| `mqtt_bridge_status` | `GET /api/mqtt_bridge/status` | bridge 连接态、broker、计数器和最近收发时间 |

MQTT 成功响应的 `data` 与对应 REST 响应正文由同一个 `config_rpc` builder 生成。两次独立请求的动态数值可能不同，但字段集合、JSON 类型和生成规则一致。`/api/remote_config/status` 不属于 MQTT RPC domain。

## 6. 状态码、错误和无响应场景

| code | 含义 | 典型来源 |
| --- | --- | --- |
| `200` | success | 读取、保存或重启成功 |
| `400` | 请求或字段非法 | `invalid json`、`missing domain`、`Invalid JSON`、字段校验失败、`unknown type` |
| `401` | 设备密码鉴权失败 | `unauthorized` |
| `404` | 操作或配置域未知 | `unknown op`、`unknown domain` |
| `500` | 读取、写入、硬件或重启失败 | 配置解析/保存失败、Ethernet 操作锁失败、SX1302 或 packet forwarder 失败 |

错误响应的 `data` 固定为 `null`，`error` 为源码错误文本。domain 内部有些失败最初生成包含 `applied=false` 等字段的对象，但信封层最终只抽取其 `error` string，因此 MQTT 调用方不应期待错误 `data` 中保留这些扩展字段。

以下请求不会产生协议错误响应，调用方只能通过超时、设备日志和 Remote Config 状态诊断：

- MQTT 消息被分片，即 `current_data_offset != 0` 或 `total_data_len != data_len`。
- payload 超过 4096 bytes。
- 深度为 6 的请求队列已满。
- 为消息缓冲区分配内存失败。
- 生成响应后 broker 已断开，响应被直接丢弃。
- 极端内存不足导致响应对象或序列化字符串无法生成。

## 7. 运行时副作用与时序

| 操作 | 持久化/副作用 | 时序与注意事项 |
| --- | --- | --- |
| `ethernet.set` | 写 `/spiffs/eth_config.json`；可切换 W5500 供电 | 供电切换在响应生成前同步执行；失败返回 `500` |
| `wifi.set` | 一次写入整份 Wi-Fi 期望态；可启停射频、重配 Soft-AP / STA | 只改 STA 或打开射频尽快执行；仅当本次会拆掉当前 Soft-AP 关联时才推迟约 500 ms；`200` 表示已落盘且已调度，不等于已关联 |
| `cellular.set` | 保存 4G 配置、更新路由优先级 | 启停或启用状态下 APN 变化会同步触发反初始化/初始化 |
| `mqtt_bridge.set` | 保存并立即重配独立 MQTT bridge | enabled/UDP 端口变化时可异步调度 packet forwarder 热重启 |
| `lora.set` | 写 `global_conf.json` | driver 不变时默认异步热重启；`restart=false` 可禁止 |
| `lora.set` 切换 `uplink_driver` | 写配置并安排整机冷重启 | 响应后约 1.5 秒调用 `esp_restart()`；重发会重复安排副作用 |
| `station.set` | 写 TC/CUPS 多个文件 | 不自动重启 station；多文件写入非原子 |
| `restart`/`lora` | 同步 stop、最长等待约 30 秒、SX1302 复位、start | worker 在此期间不能处理后续请求 |
| `restart`/`system` | 响应后冷重启 | 调用发布后约 800 ms 执行 `esp_restart()`；MQTT publish 为异步接口，不能视为 broker 已确认收到 |

## 8. mosquitto 联调流程

### 8.1 准备变量并订阅响应

以下命令按当前仓库默认 Topic 展开。占位变量避免把设备密码和 broker 密码写入仓库；只在本机 PowerShell 会话中替换真实值，不要把替换后的命令、历史记录或脚本提交到仓库。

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

    # -Compress 生成单行 JSON；ConvertTo-Json 会正确转义密码和字符串中的引号、反斜杠及控制字符。
    $payload = $Request | ConvertTo-Json -Depth 8 -Compress
    $oldOutputEncoding = $global:OutputEncoding
    try {
        # Windows PowerShell 5.1 的原生 pipeline 读取全局 OutputEncoding；临时改为无 BOM UTF-8。
        $global:OutputEncoding = New-Object System.Text.UTF8Encoding($false)
        if ($useBrokerAuth) {
            $payload | & mosquitto_pub -h $brokerHost -p $brokerPort -u $brokerUser -P $brokerPassword -t $requestTopic -q 1 -s
        } else {
            $payload | & mosquitto_pub -h $brokerHost -p $brokerPort -t $requestTopic -q 1 -s
        }
        $publishExitCode = $LASTEXITCODE
        if ($publishExitCode -ne 0) {
            throw "mosquitto_pub 发布失败，退出码：$publishExitCode"
        }
    } finally {
        $global:OutputEncoding = $oldOutputEncoding
    }
}
```

认证 broker 的完整订阅调用如下；无认证 broker 使用第二条。按实际环境只执行一条：

```powershell
# broker 要求用户名和密码
mosquitto_sub -h $brokerHost -p $brokerPort -u $brokerUser -P $brokerPassword -t $responseTopic -q 1 -v

# broker 不要求认证
mosquitto_sub -h $brokerHost -p $brokerPort -t $responseTopic -q 1 -v
```

> **Broker 凭据暴露风险：** `-P $brokerPassword` 会把 broker 密码放在原生进程命令行中，可能被同机进程查看工具、审计程序或命令历史捕获；长时间运行的 `mosquitto_sub` 暴露窗口尤其长。联调必须使用专用、短期、仅允许本设备 request/response Topic 的最小 ACL 账户，完成后立即撤销或轮换。若已部署的 mosquitto 版本和平台支持密码文件、受保护环境或其他不进入进程命令行的凭据来源，应优先按该版本官方说明使用更安全方式。

先在一个 PowerShell 窗口保持订阅，再在另一个窗口重新粘贴变量与 `Publish-RemoteConfig` 定义并发布。后续示例全部先构造 hashtable，再由 `ConvertTo-Json -Depth 8 -Compress` 生成单行 payload，不直接把 `$devicePassword` 拼接进 JSON。helper 使用 `mosquitto_pub -s` 从 stdin 读取消息，避免 Windows PowerShell 5.1 旧式原生参数传递剥除 JSON 引号；PowerShell pipeline 通常会在 payload 末尾附加换行，该换行属于 JSON 允许的外围空白，不改变消息内容。Windows PowerShell 5.1 的原生 pipeline 实际读取全局编码变量，因此 helper 必须短暂修改 `$global:OutputEncoding`；无论发布成功或失败，`finally` 都会恢复调用前的全局值。发布期间不要在同一 PowerShell 进程并行运行依赖其他原生 stdin 编码的任务。原生进程非零退出码会转为 PowerShell 异常，调用方不得把该次发布视为成功。

### 8.2 九个 domain 的 GET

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

> **WireGuard 域说明**：
> - `domain: "wireguard"` 支持 `get` / `set`，持久化于 `/spiffs/wireguard_config.json`，`set` 后热生效（无需重启）。`get` 不回传明文 `private_key` 与 `peer.preshared_key`，改为返回 `private_key_set`、`public_key`（由私钥实时派生）和 `peer.preshared_key_set`；`set` 时省略或传空串 `""` 保留既有密钥，传 `peer.clear_preshared_key: true`（或 `peer.preshared_key: null`）可清除已存 PSK。`peer.allowed_ips` 支持 1～8 条 IPv4 CIDR（含 `0.0.0.0/0` 全局隧道模式）。
> - `domain: "wireguard_status"` 为只读状态域（`set` 返回 `404`），返回 `enabled`、`state`、`peer_up`、`time_synced`、`interface_ip`、`public_key`、`endpoint`、`endpoint_ip`、`uplink`、`routing_mode`、`last_handshake_epoch`、`last_handshake_age_s`、`uptime_s`、`tx_bytes`、`rx_bytes`、`tx_packets`、`rx_packets`、`handshake_count`、`last_error`。

### 8.3 六个配置 domain 的代表性 SET

先在测试设备确认目标值，尤其是网络、broker 和上行驱动配置。以下示例使用最小代表性变更，仍会写入设备配置。

```powershell
Publish-RemoteConfig @{ request_id = 'set-ethernet-001'; auth = $devicePassword; op = 'set'; domain = 'ethernet'; data = @{ is_dhcp = $true; power_on = $true } }
Publish-RemoteConfig @{ request_id = 'set-wifi-001'; auth = $devicePassword; op = 'set'; domain = 'wifi'; data = @{ enabled = $true; channel = 6; max_connections = 4 } }
Publish-RemoteConfig @{ request_id = 'set-lora-001'; auth = $devicePassword; op = 'set'; domain = 'lora'; data = @{ server_address = 'thinklink.manthink.cn'; restart = $false } }
Publish-RemoteConfig @{ request_id = 'set-cellular-001'; auth = $devicePassword; op = 'set'; domain = 'cellular'; data = @{ enabled = $true; apn = 'cmnet'; priority = 'backup' } }
Publish-RemoteConfig @{ request_id = 'set-mqtt-bridge-001'; auth = $devicePassword; op = 'set'; domain = 'mqtt_bridge'; data = @{ enabled = $false; qos_up = 0; qos_dn = 0; local_port_up = 1700; local_port_dn = 1701 } }
Publish-RemoteConfig @{ request_id = 'set-station-001'; auth = $devicePassword; op = 'set'; domain = 'station'; data = @{ tc = @{ uri = 'wss://lns.example.com/router' } } }
```

### 8.4 失败场景

```powershell
Publish-RemoteConfig @{ request_id = 'bad-auth-001'; auth = 'definitely-wrong'; op = 'get'; domain = 'ethernet'; data = @{} }
Publish-RemoteConfig @{ request_id = 'unknown-op-001'; auth = $devicePassword; op = 'inspect'; domain = 'ethernet'; data = @{} }
Publish-RemoteConfig @{ request_id = 'unknown-domain-001'; auth = $devicePassword; op = 'get'; domain = 'unknown'; data = @{} }
```

预期分别得到 `401 unauthorized`、`404 unknown op`、`404 unknown domain`。每次测试都使用不同 `request_id`，并设置客户端超时处理无响应场景。

### 8.5 危险重启命令

> **警告：以下命令有真实副作用，只能在获准的测试设备上单独执行。** LoRa 重启会中断 packet forwarder，最长可能阻塞约 30 秒；系统重启会在响应发布约 800 ms 后冷重启整机。不要批量执行，不要自动重试。

```powershell
Publish-RemoteConfig @{ request_id = 'restart-lora-001'; auth = $devicePassword; op = 'restart'; domain = 'ignored'; data = @{ type = 'lora' } }
```

> **再次警告：下一条命令会重启整台 GD6。**

```powershell
Publish-RemoteConfig @{ request_id = 'restart-system-001'; auth = $devicePassword; op = 'restart'; domain = 'ignored'; data = @{ type = 'system' } }
```

## 9. 安全与实现限制

- `auth` 是设备 Web 登录密码；`remote_config.password` 是 broker 密码；`mqtt_bridge.password` 又属于另一个独立 MQTT 客户端。三者不可混用。
- 生产环境应使用 `mqtts://`、可信 CA，按需启用 mTLS，并限制 request/response Topic ACL；response 发布权限也承载主动状态。TLS 只保护传输，不能替代设备密码鉴权。
- 固件不校验请求实际到达的 Topic 字符串，只订阅已配置 request Topic；broker ACL 应阻止未授权发布者。
- `request_id` 无去重能力；订阅方必须通过 `request_id` 区分 `periodic-status` 与普通 RPC 响应；服务端超时后重试 `set`/`restart` 前必须评估重复副作用。
- 请求只接受单个 MQTT event 中完整交付的 payload。即使总长不超过 4096 bytes，发生分片也会被静默丢弃。
- 不同 domain 的类型和范围校验强度不同。客户端不得依赖非法值被统一拒绝，应按本文字段类型发送，并在 SET 后执行 GET 回读。
- RPC 响应和周期状态的 publish 都使用异步 API；RPC 响应在调用前判断 broker 是否连接，周期状态还会校验预期连接代数。代码不检查消息 ID、PUBACK 或发布返回值，`tx_response_count` 也不代表 broker 已确认。
- worker 串行处理请求；长时间 LoRa restart 会阻塞后续队列请求，队列满后新请求无响应。
- 凭据 GET 只返回是否存在；不要通过日志、测试 payload 或仓库文件保存真实密码、证书私钥。

## 10. 源码对应关系

| 协议内容 | 当前事实来源 |
| --- | --- |
| 周期综合状态的固定信封、连接触发、60 秒调度和断线语义 | `src/remote_config.c` 的 `build_periodic_status_message()`、`worker_task()`、`mqtt_event_handler()` |
| 默认 Topic、队列深度、payload 上限 | `src/remote_config.c` 的 `TOPIC_REQ_FMT`、`TOPIC_RESP_FMT`、`RC_QUEUE_DEPTH`、`RC_MAX_PAYLOAD` |
| 响应发布、请求信封、鉴权、操作、状态码和 restart 响应 | `src/remote_config.c` 的 `publish_response()`、`handle_request()` |
| MQTT 分片、超长、内存和队列丢弃 | `src/remote_config.c` 的 `mqtt_event_handler()` |
| Client ID、网络时序、QoS/TLS、响应 retain | `src/remote_config.c` 的 `start_mqtt()`、`publish_response()` |
| Gateway ID、默认 username、Topic 展开 | `src/remote_config.c` 的 `load_gateway_id()`、`remote_config_start()` |
| 通道设置字段和默认值 | `src/remote_config_settings.h`、`src/remote_config_settings.c`、`data/remote_config.json` |
| `restart` 行为 | `src/config_rpc.c:239-263`、`src/config_rpc.h` |
| 六个可写配置 domain 与三个只读状态 domain 的字段、校验、持久化和副作用 | `src/config_rpc.c:268-1500` |
| domain 分发、missing/unknown domain | `src/config_rpc.c:1505-1548` |
| Wi-Fi 期望态提交、缓冲上限与 apply 计划 | `src/wifi_desired.c` 的 `wifi_desired_commit()`、`src/wifi_desired.h` 的容量宏 |
| Soft-AP / 射频 / STA 执行（含推迟重启） | `src/wifi_ap.c` 的 `wifi_desired_execute()` |
| MQTT bridge 固定字符串缓冲容量 | `src/mqtt_bridge_config.h:25-38`、`src/config_rpc.c:892-935` |
| Station URI 256-byte GET 缓冲与 8192-byte SET 校验差异 | `src/config_rpc.c:966-1032` |
| 当前 Gateway ID 与 LoRa 示例值 | `data/global_conf.json` |
| 当前 Ethernet、Wi-Fi、Cellular、MQTT bridge 示例默认值 | `data/eth_config.json`、`data/wifi_ap.json`、`data/cellular_config.json`、`data/mqtt_bridge_config.json` |

联调验收建议按“订阅响应 → 九域 GET → 选定字段 SET → GET 回读 → 错误用例”的顺序执行。危险 restart 用例必须最后单独执行，并结合串口日志和业务链路确认恢复结果。
