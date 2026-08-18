# Wi-Fi 期望态：一次提交射频、Soft-AP 与 STA

规格已确认，可供实现。工单标签目标：`ready-for-agent`（本机当前无 `gh`，尚未发到 GitHub Issues）。

## Problem Statement

控制台或 MQTT 改 STA 时，经常不能马上连上已存网络；有时还把正在用的 Soft-AP 踢掉。同一条 `wifi.set` 会把射频、Soft-AP 参数、STA 启用、STA 凭据拆成三次读改写，字段合并规则散在三处，STA 调度失败仍可能回报成功。现场只能靠重启或再保存一次碰运气。

## Solution

把射频、Soft-AP 参数、STA 启用、STA 凭据收成一份 **Wi-Fi 期望态**。REST 与 MQTT 仍走同一条 `wifi.set` / `wifi.get`，只翻译 JSON；合并、一次落盘、何时动电台由期望态 module 完成。开机与长按开射频走同一套实现。保存成功表示已落盘且已调度执行，不表示已经关联；关联看随后的状态。

## User Stories

1. As a 现场维护人员, I want 在控制台只打开 STA 启用、不改 SSID 和密码, so that 网关立刻按已存 STA 凭据去关联，而不必重启。
2. As a 现场维护人员, I want 只改 STA 的 SSID 和密码, so that STA 启用保持原样，换网后仍按原来的开关决定是否关联。
3. As a 现场维护人员, I want 省略 STA 密码或留空, so that 已存密码不被清掉。
4. As a 现场维护人员, I want 省略 STA 启用, so that 不会被默写成关闭并掉线。
5. As a 现场维护人员, I want 显式关闭 STA 启用, so that 断开 STA 但保留 STA 凭据，以后还能再打开。
6. As a 现场维护人员, I want 关掉 Wi-Fi 射频, so that Soft-AP 与 STA 一起停掉，而不是只断 STA。
7. As a 现场维护人员, I want 打开 Wi-Fi 射频, so that Soft-AP 按已存参数恢复，STA 在已启用且凭据非空时自动关联。
8. As a 现场维护人员, I want 改 Soft-AP 密码、信道或最大连接数, so that 新参数落盘，并且只在必要时才重启 Soft-AP。
9. As a 现场维护人员, I want 只改 STA、不改 Soft-AP 参数, so that 我正连着的 Soft-AP 不会被无故踢掉。
10. As a 现场维护人员, I want 改 Soft-AP 参数后仍能先收到保存成功的回包, so that 浏览器在电台重启前把响应拿完。
11. As a 现场维护人员, I want GET 看到射频、只读 Soft-AP SSID、信道、连接数、两端 `password_set`、STA 启用和 STA SSID, so that 我知道落盘后的期望态，而看不到明文密码。
12. As a 现场维护人员, I want 保存后立刻 GET 回读, so that 即使电台还没执行完，页面上的期望态已经是新值。
13. As a 远程运维, I want MQTT `wifi.set` 与控制台 PUT 行为完全相同, so that 我不用记两套合并规则。
14. As a 远程运维, I want 只发 `{sta:{enabled:true}}`, so that 设备用已存 SSID 关联，包括产测残留的那份凭据。
15. As a 远程运维, I want 只发 `{sta:{ssid,password}}`, so that 开关不变，只换 STA 凭据。
16. As a 远程运维, I want `wifi.set` 落盘成功时仍是 `200` 且 `applied: true`, so that 现有客户端不用改成功判定。
17. As a 远程运维, I want STA 落盘或调度执行失败时不要再收到 `200`, so that 我不会把「没排上重配」当成成功。
18. As a 远程运维, I want `200` 仍不表示已经关联, so that 我继续用后续 GET / 状态确认 STA 是否连上。
19. As a 远程运维, I want MQTT 改 STA 时若走的是以太网或 4G, so that 设备不必为了刷 Soft-AP 回包而空等半秒。
20. As a 网关开机过程, I want 读出已存 Wi-Fi 期望态并用与 `wifi.set` 同一条路径实现它, so that 「保存后能连」和「重启后能连」不再分叉。
21. As a 现场人员, I want 长按恢复出厂流程里打开射频, so that Soft-AP 救援仍可用，且写盘与执行不再走旁路。
22. As a 现场人员, I want 完整恢复出厂仍能清掉 STA 凭据, so that ADR-0001 禁止的「空串忘记凭据」仍有唯一合法出口。
23. As a 配置通道, I want JSON 键名和类型错误（例如顶层 `enabled` 不是 boolean）仍在翻译层拒绝, so that 期望态 module 只看见合法补丁。
24. As a 配置通道, I want 顶层 `ssid` 继续接受但忽略, so that 旧客户端不会改掉由 GatewayID 派生的 Soft-AP SSID。
25. As a 状态页, I want Soft-AP 是否已 started、STA 是否已拿到 IP、RSSI 仍来自运行时观察, so that 期望态和链路事实不会混成一张表。
26. As a 扫描用户, I want `wifi.scan` 继续可用, so that 加深期望态不会拿走找网能力。
27. As a 以太网/4G 口, I want DHCP hostname 行为保持原样, so that 这次改动不碰身份派生。
28. As a 实现者, I want 一份类型化补丁用「出现 / 未出现」表达省略, so that 空串、省略和 `false` 不会在 bool 参数里塌缩。
29. As a 实现者, I want `present` 且空串的凭据按「保留已存」处理, so that 翻译层可以按「字段在不在」一对一映射，不必再猜空串。
30. As a 实现者, I want JSON 里没有 `sta` 对象时整段 STA 都不动, so that 只改信道不会误调度 STA 重配。
31. As a 实现者, I want JSON 里有 `sta` 但字段全省略时不改 STA 启用和凭据, so that `{"sta":{}}` 不是一次误伤。
32. As a 实现者, I want 缺文件时使用与今天一致的默认期望态, so that 首次启动行为不变。
33. As a 测试者, I want 在不启动电台的情况下断言落盘后的期望态和 apply 计划, so that 回归不再靠源码字符串锁调用顺序。
34. As a 测试者, I want 断言「只改 STA → 立刻重连、不推迟拆 Soft-AP」, so that 「保存后立刻连」不会再被 Soft-AP 写路径踩掉。
35. As a 测试者, I want 断言「Soft-AP 参数变了且射频保持开 → 推迟重启 Soft-AP」, so that 回包仍能从当前关联发出。
36. As a 测试者, I want 断言「关射频 → 推迟停栈」, so that 正在 Soft-AP 上的客户端先拿到响应。
37. As a 测试者, I want 开机路径与 `wifi.set` 共用计划执行, so that 不会再出现「只有开机那条会重连」。
38. As a 后续维护者, I want 旧的「先 save Soft-AP 再 save STA」源码合约测试删掉, so that 正确拆分不会被字符串断言冻住。
39. As a 后续维护者, I want GatewayID 派生 Soft-AP SSID 的现有测试留下, so that 本次范围外的身份规则不被误伤。
40. As a 协议读者, I want 远程配置文档不再写「STA 保存失败仍可能 200」, so that 文档与新的错误行为一致。

## Implementation Decisions

- 新建 **Wi-Fi 期望态** module，独占这份持久化目标的运行时读写。射频、Soft-AP 参数、STA 启用、STA 凭据一次合并、一次落盘。
- 遵守 ADR-0001：省略 ≠ 空串 ≠ `false`；空串不能清凭据；不提供「STA 启用为真但先不关联」；清凭据只能恢复出厂或写入新的非空 SSID。`{sta:{enabled:true}}` 在已存 SSID 非空时会关联，包括产测残留。
- 配置核只做 JSON 翻译：键名、boolean 类型检查、把「字段是否出现」填进补丁。不再回读已存值做合并，不再直接调用旧的分别 save / 开关射频。
- 生产 interface 四个入口：提交补丁（落盘并执行）、读取视图、开机实现已存期望态、整份替换存储。配置核只调用前两个。
- 开机入口负责协议栈拉起，再同步执行已存期望态，不推迟。空补丁提交是恒等合并，不是开机。
- 整份替换只写盘、不执行，供恢复出厂清凭据；随后重启由开机入口接手。长按仅开射频走普通提交，补丁只带「射频 = 开」。
- 配置核看不见 apply 计划。生产提交在内部完成「提交 + 执行」。
- 内部 seam（仅测试与生产提交的实现使用）：补丁 → 新期望态 + apply 计划 + 文件。电台不是可替换 adapter。
- GET 走同一 module：返回已持久化的期望态投影，含两端 `password_set`、只读 Soft-AP SSID。不返回明文密码。GET 的射频是期望值，不是「Soft-AP 此刻是否 started」。
- 运行时观察（Soft-AP 是否 started、STA 是否已连、IP/RSSI、netif、扫描、hostname）留在原 Wi-Fi 运行时 module，不并进期望态。
- 旧的分别 load/save、单独开关射频并持久化，从生产 interface 删除，避免第二条写路径。
- 一份存储文档，本 module 是运行时唯一字段级写者。出厂镜像替换必须走整份替换入口。
- Soft-AP 密码与 STA 凭据同一条保留规则：未出现，或出现但空串，都保留已存。
- 顶层 `enabled` 只表示 Wi-Fi 射频。关 STA 只能改 STA 启用。
- 顶层 `ssid` 仍可出现在 JSON 里，翻译层忽略，不进入补丁。
- 仅当本次执行会拆掉当前 Soft-AP 关联时才推迟约 500 ms：Soft-AP 参数变化且射频保持开，或关掉射频且 Soft-AP 当时在跑。只改 STA、或打开射频，尽快执行。
- 一条 execute，禁止再拆成 Soft-AP 一条任务、STA 一条任务。Soft-AP 重启时在 start 前装入 STA。
- 落盘成功且执行已启动或已排上 → 对调用方成功（线协议 `200` / `applied: true`）。落盘失败或未能调度执行 → 错误（`500`）。STA 关联失败不是提交失败。
- 缺文件时的默认期望态与现行一致：射频开、默认 Soft-AP 密码与信道/连接数、STA 关闭、凭据空。
- 不引入 generation cursor、preview、patch 组合代数、电台函数表。没有第二个运行时写者。
- 线协议字段名与成功 body 形状保持不变。文档须删掉「STA 保存失败仍可能 200」，并写明推迟只发生在会拆 Soft-AP 时。

下列类型形状来自 design-it-twice 混合方案，比散文更能钉死补丁与计划：

```c
/* 补丁：has_* 表示该字段在请求里出现。has_sta 表示 JSON 有 sta 对象。
 * has_ssid/has_password 且内容为空串 → 保留已存（ADR-0001）。 */
patch {
  has_rf_enabled, rf_enabled,
  has_password, password,          /* Soft-AP */
  has_channel, channel,
  has_max_connections, max_connections,
  has_sta,
  sta { has_enabled, enabled, has_ssid, ssid, has_password, password }
}

view {                             /* GET：无明文密码 */
  rf_enabled,
  ssid,                            /* 只读派生 Soft-AP SSID */
  channel, max_connections, password_set,
  sta { enabled, ssid, password_set }
}

plan.kind:
  UNCHANGED | STA_NOW | RF_ON_NOW | SOFTAP_DEFER | RF_OFF_DEFER
```

## Testing Decisions

好测试只打可观察结果：补丁进去之后，存储里的 Wi-Fi 期望态是什么、apply 计划是哪一种、GET 视图是否一致。不断言函数名、调用顺序、源码子串，也不断言 `esp_wifi_*` 有没有被点到。

**测试 seam（仅此一条新 seam）：** Wi-Fi 期望态的内部提交。输入是类型化补丁，输出是新期望态、apply 计划和落盘文件。这是能看见「会不会拆 Soft-AP、会不会马上重连 STA」的最高点；再往上的 JSON/HTTP 看不见计划，再往下就要 mock 电台（已否决）。

生产提交 = 该 seam + 执行。host 测试只编提交与存储，不链电台。配置核的翻译保持薄，不在本规格里另开第二条合同测试面。

必覆盖的外部行为：

- 只置 STA 启用为真、已存 SSID 非空 → 启用写入、凭据不变、计划为立刻 STA。
- 整段 `sta` 未出现 → STA 段与计划都不因 STA 而变。
- 空串密码 / 省略密码 → 已存密码仍在。
- 省略 STA 启用 → 已存开关仍在。
- Soft-AP 信道变化且射频保持开 → 推迟 Soft-AP 重启。
- 射频开→关 → 推迟关射频。
- 射频关→开 → 立刻开射频。
- 提交成功后 GET 与文件一致；`password_set` 正确。
- 整份替换后文件是新文档；补丁路径不能靠空串清空凭据。

现有源码合约测试里，锁「先 Soft-AP save 再 STA save / 任务调用顺序」的那些在新测试落地后删除。锁 GatewayID → Soft-AP SSID / hostname 的留下。前端对 PUT 的 mock 测试可留，它们测的是控制台，不是本 module。

本仓库大量固件回归是 Python 读源码。本次不要再加那种。host 侧直接打提交 seam（与现有「可在主机跑」的脚本测试同级，但断言行为而不是文本）。

## Out of Scope

- Soft-AP SSID 由 GatewayID 派生的规则本身
- 各口 DHCP hostname
- Wi-Fi 扫描
- 上行选择与默认口
- 控制台把 Soft-AP / STA 拧成互斥 mode
- 网关综合状态 snapshot、故障灯、MQTT 会话去重
- 改 REST/MQTT 成功 body 的形状，或让 `200` 等待关联完成
- 字段级忘记凭据、或「启用但不关联」
- 为电台或时钟引入可替换 adapter

## Further Notes

- 领域词用仓库根目录术语表：STA、Soft-AP、Wi-Fi 射频、STA 启用、STA 凭据、Wi-Fi 期望态。不要写 client / station / hotspot / Wi-Fi 配置。
- ADR-0001 是既定协议，本规格落实它，不重开。
- 远程配置协议里「约 500 ms 双任务重配」和「STA 保存失败仍可能 200」两段须随实现改掉。
- 实现阶段不要把 apply 计划送进 MQTT/HTTP 响应。
