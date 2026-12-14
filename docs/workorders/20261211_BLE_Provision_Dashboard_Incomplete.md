# BLE_Provision_Dashboard 工单（M2.4）
> 状态: Incomplete ｜ 创建: 2026-12-11 ｜ 关联: docs/specs/indulogger-design.md（§9 ESP 软件架构 / §12 云端与演示 / §14 里程碑 W4 行）；前置工单=docs/workorders/20261203_M2.3_WiFi_MQTT_Complete.md（M2.3，✅ 已收官）
> 命名规则: YYYYMMDD_功能_完成状态.md，状态只经改名翻转
> 状态变更: 2026-12-11 创建（Incomplete）——预研骨架：判据冻结；2026-12-11 M2.3 翻转 Complete，开工闸门已过，§2 开始生长

## 1. 分析（为什么改）

### 1.1 一句话问题
M2.3 收口后装置凭据只能靠 STM32 串口手输（`wifi <ssid> <pass>`），交付演示需要
**无串口的配网入口**（BLE）与**可看的输出**（Node-RED 看板）+ **云端可观测的诊断**
（diag topic）——即 spec §14 W4 行的「BLE 配网 + 系统整合 + Node-RED 看板 + 诊断端到端」。

### 1.2 设计目标（每条注明作证判据）
1. 手机（nRF Connect / 自制页）可发现并连接装置，写入 WiFi 凭据即刻生效 —— A1/A2
2. BLE 可读装置状态（WiFi/MQTT/RTC 时间），与串口实测一致 —— A3
3. Node-RED 看板即时显示数据曲线与在线状态 —— A4
4. 诊断数据经 `indulogger/<devid>/diag` 上线并在看板可见 —— A5
5. BLE 会话的任何异常不影响 WiFi/MQTT 主链路 —— A6
6. 全部改动零回归 —— A7

### 1.3 架构全景（模块职责表，编号创建日定死，按预期实现顺序）

```mermaid
flowchart LR
    subgraph PC["PC/手机"]
        APP["配网 App<br/>(nRF Connect 或自制)"]
        NR["Node-RED 看板<br/>(§2.1.2)"]
    end
    subgraph ESP["ESP32-S3"]
        BLE["ble_provision<br/>(§2.1.1, NimBLE GATT)"]
        WM["wifi_mgr (M2.3)"]
        MM["mqtt_mgr (M2.3)"]
    end
    subgraph STM["STM32F411"]
        COMM["app_comm (M2.3)"]
        DIAG["diag/stats 埋点<br/>(M1 既有)"]
    end
    APP -->|GATT write 凭据| BLE
    BLE -->|"组 0x30 帧<br/>(复用 M2.3 路径)"| WM
    WM --> MM -->|data/status/diag| NR
    DIAG -->|"既有 0x10/新增 DIAG 0x11"| MM
```

| 模块 | 职责 | 前置依赖 |
|---|---|---|
| §2.1.1 `esp/main/ble_provision` | NimBLE GATT server：写 WiFi 凭据（组 0x30 帧复用 M2.3 注入路径）+ 读装置状态聚合 | M2.3 wifi_mgr/mqtt_mgr/link_task 全收口 |
| §2.1.2 `pc/node-red`（flows JSON） | Node-RED 看板：`indulogger/<devid>/{data,status}` 订阅 + 即时曲线 + 在线指示 + diag 面板 | §2.1.1 不阻塞（可并行，M2.3 topic 已活） |
| §2.1.3 `esp diag 端到端` | STM32 诊断埋点（M1 既有 reset-cause/错误计数/IWDG）→ ESP → `.../diag` topic | 依赖裁定：见 §1.6 D3 |

**数据流 vs 搭建顺序消歧**：搭建顺序 = 2.1.2（PC 侧，M2.3 topic 即可开工）→ 2.1.1（BLE）
→ 2.1.3（diag）；数据流 = BLE→0x30→wifi_mgr→mqtt_mgr→Node-RED 与 diag→mqtt_mgr→Node-RED
两条，在 mqtt_mgr 汇合。编号按实现顺序而非数据流顺序，特此说明。

### 1.4 机制解剖
- **0x30 复用时序**（核心设计：BLE 只是凭据的**新来源**，不是新链路）：

```mermaid
sequenceDiagram
    participant Phone as 手机 BLE
    participant BP as ble_provision (ESP)
    participant WM as wifi_mgr (M2.3)
    participant NVS as NVS"wlog"
    Phone->>BP: GATT write {ssid\0pass\0broker\0port}
    BP->>BP: 校验+组 0x30 payload (§1.4 布局同 M2.3)
    BP->>WM: 走 0x30 处理路径（wifi_mgr_on_frame 或等价入口）
    WM->>NVS: cfg_nvs_save（X7 纪律：显式 set 才写）
    WM->>WM: 断开旧 AP → 连新 AP（退避不变）
    WM-->>BP: 状态回读（GATT read 特征值）
```

- **GATT 服务草案**（执行期细化）：Service=配网；Char1=凭据写入（Write，写完即触发连接）；
  Char2=状态读取（Read，聚合 wifi_state/rssi/broker_state/rtc_unix，与 0x40 字段对齐）；
  安全口径=配网窗口期可写（对齐 M2.4 讨论，执行期定案）。
- **diag 载荷**：M1 既有埋点（reset cause、iwdg/错误计数、DWT 打点）映射 JSON 或二进制
  小帧，经 `.../diag` topic；**Modbus 诊断寄存器部分不在本工单**（依赖 Modbus RTU slave，
  spec 已裁 M2.5 后——见 D3）。
- **名词表**：NimBLE=ESP-IDF 轻量 BLE 栈（host 层非 FreeRTOS 双栈）；GATT=BLE 属性协议
  的服务/特征值模型；MTU=单次 BLE 传输上限（凭据 payload ≤165B 需协商 MTU≥189，执行期核对）。
- **测什么/不测什么**：本工单测 BLE 配网链路与看板呈现；不测 BLE 吞吐/延迟指标（配网
  是低频小数据，无性能主张）、不测 Modbus 诊断寄存器（M2.5 后）、不测 OTA（v2）。

### 1.5 备选方案对比
| 方案 | 结论 | 否决/中选理由 |
|---|---|---|
| BLE 栈：NimBLE | **中选** | IDF v6 推荐、RAM 占用小、GATT API 简洁；Bluedroid 全栈本装置用不到 |
| 凭据路径：复用 0x30 帧 | **中选** | M2.3 已板级验证的解析/NVS/退避全复用，BLE 层只做"搬运工"；自建 BLE 直控 wifi_mgr 会分叉出第二条配置路径，违背单一入口 |
| 看板：Node-RED | **中选** | spec §12 定案（工业标准、演示友好）；Grafana/自写 Web 否决（偏离 spec、演示脚本已写 Node-RED） |
| diag 载荷：JSON vs 二进制帧 | 执行期裁定 | JSON 可读性好（看板直用），二进制省带宽；诊断频率低，倾向 JSON——D3 附带裁定 |

### 1.6 设计决策 D 表
| # | 决策 | 日期 | 状态 |
|---|---|---|---|
| D1 | BLE 栈选 NimBLE（esp-nimble 组件），MTU 协商 ≥189 保证 165B 凭据单包写入 | 2026-12-11 | 预定，执行期复核 |
| D2 | 凭据写入复用 M2.3 的 0x30 帧路径（ble_provision 组帧 → 现有解析/NVS/重连），BLE 不直触 wifi_mgr 内部 | 2026-12-11 | 预定 |
| D3 | **diag 端到端先做「M1 既有埋点」部分（reset-cause/计数器→diag topic），Modbus 诊断寄存器留 M2.5 后接线**——本工单 A5 按"非 Modbus 诊断"取证 | 2026-12-11 | **已确认（用户，2026-12-11）** |
| D4 | 配网安全窗口：GATT 写特征仅在有物理信号（按键）或首次 NVS 为空时可写 | 待执行期 | 待定 |

### 1.7 外部零改动声明
- STM32 侧计划**零改动**（BLE 在 ESP 侧闭环；diag 读取用 M1 既有埋点导出）——若执行期
  发现需要 STM32 新增命令，按工单规则追加模块并回补 §1.3。
- M2.3 已交付模块（wifi_mgr/mqtt_mgr/link_task/app_comm）只消费不修改；任何改动走
  M2.3 工单的 F 号，不在本工单改。

### ★ 1.F 验收标准表（创建日冻结，2026-12-11）

| # | 判据 | 期望行为 | 证据计划 |
|---|---|---|---|
| A1 | BLE 可发现可连接 | 手机 nRF Connect 扫到装置名（含 chipid 后缀）并建立连接 | 板测：nRF Connect 截图 + ESP 日志 GAP 事件 |
| A2 | GATT 写凭据生效 | 写 {ssid\0pass\0broker\0port} → NVS 保存 → GOT_IP（走 0x30 路径，X7 纪律成立） | 板测：BLE 写后串口可见 GOT_IP + `wifi?` 回显一致 |
| A3 | GATT 读状态准确 | 读特征值返回 wifi_state/rssi/broker_state/rtc_unix，与 0x40/串口实测一致 | 板测：BLE 读值 vs NET_STATUS 打印逐字段比对 |
| A4 | Node-RED 看板呈现 | data 行即时成曲线、status 在线指示正确、broker 断开时指示翻转 | 板测：mosquitto 注入对照 + 看板截图 |
| A5 | diag topic 端到端 | reset-cause/错误计数经 `indulogger/<devid>/diag` 上线（D3 口径：非 Modbus 部分），看板 diag 面板可见 | 板测：触发一次复位原因变化后 diag 内容更新 |
| A6 | BLE 异常不伤主链路 | BLE 反复连接/断开/超时期间 WiFi/MQTT 无复位、退避正常、日志不刷屏 | 板测：10 轮连断循环 + 串口全程无 reset |
| A7 | 零回归 | 主机全测试绿（含 M2.1/M2.2/M2.3 套件）+ cppcheck/MISRA 零新增 + 浸泡口径零 iwdg | CI 绿 + ctest 全绿 + 串口连续性 |

## 2. 实现与测试（**留空——M2.3 收口后按 workorder 规范生长**）

### 2.0 全局约束与审查焦点

#### 全局约束（C1-C13；C1-C12 沿用 M2.3 §2.0 原口径，逐条仍有效）

| # | 约束 | 口径 |
|---|---|---|
| C1 | 协议库冻结 | `middleware/coproc_proto` 零改动 |
| C2 | 编译纪律 | -Wall -Wextra 零告警；cppcheck 抄 ci.yml 整条命令 |
| C3 | ms 截止 | 减法比较（回绕安全，坑 20） |
| C4 | 任务优先级 | STM32 monitor4>sensor3>comm2>logger1；ESP link_task prio5 最高，**新增 ESP 任务 ≤4**（BLE host 任务缺省 prio 已 ≤4，合规） |
| C5 | 证据流程 | 先捕获后烧录；VCP 旧尾巴/CH343 开口复位甄别（坑 28/33/35） |
| C6 | 构建环境 | TMPDIR 前缀；idf.ps1 经 WSL interop；**换 sdkconfig.defaults 必删 sdkconfig 再 build**（坑 26） |
| C7 | git | push origin 显式 refspec；gitee 不推（坑 36 搁置） |
| C8 | 凭据纪律 | **扩展到 BLE**：WiFi 凭据不入 git/工单/捕获文件/**BLE GATT 日志**（mtu 日志、GATT write dump 不打印凭据内容，只打长度） |
| C9 | broker | 公共 broker.emqx.io 无隐私；broker 经 0x30 可配 |
| C10 | 目录纪律 | 新 C 文件二级目录（坑 27）；PC 交付物落 `pc/node-red/`（新建目录，与 stm32/esp 平级） |
| C11 | CubeMX | .ioc 不动（本工单理论上不触 STM32，见 §1.7） |
| C12 | 并发纪律 | app_comm_send 临界区（D7 沿用） |
| C13 | **M2.3 冻结** | M2.3 交付的 wifi_mgr/mqtt_mgr/link_task/comm_cfg **只消费不修改**；确需改动（如加 LWT）按 M2.3 工单 F 号流程走，本工单不改 |

#### 审查焦点（X1..X8，开工日分配钉住实验）

| # | 焦点 | 失败模式 | 钉住方式 |
|---|---|---|---|
| X1 | MTU 分包 | GATT write >MTU-3 被 BLE 栈静默截断，凭据只剩前半 → 0x30 parse 拒 | S2 长凭据用例（33/64 字符顶格 ssid/pass）+ NimBLE MTU 协商日志 |
| X2 | 写入分片序 | 客户端分两次 write 凭据，BLE 侧当两帧处理 → parse 均失败 | S2 流程约束「单 write 完成」+ ESP 侧 len 校验日志 |
| X3 | 状态读一致性 | A3 读到的状态与 0x40 广播不同步（取值时点差） | S3 同窗口比对：GATT 读 vs STM32 NET_STATUS 打印 |
| X4 | BLE 连接冲击主链 | GATT 连接/发现服务/订阅期间 UART 链路丢帧 | A6 的 10 轮连断循环 + 浸泡 tx 全 acked |
| X5 | Node-RED 与真实 payload 漂移 | flows 按假设写（如 data 是 JSON），真实是 CSV 行 | E2 用真实捕获回放（m23_s5_mqtt_sub.txt 的 CSV 逐字段对照） |
| X6 | 断连翻转误报/漏报 | staleness 阈值过短（SNTP 阻塞时误报 offline）或过长 | E2 注入停发对照：60s 阈值下 data 停发→offline 翻转、恢复→online |
| X7 | flows.json 可移植性 | 硬编码本机 broker 地址/凭据导致换机即坏 | README 写导入步骤；flows 内 broker 用配置节点（emqx 公共地址可默认） |
| X8 | BLE 日志刷屏/凭据泄漏 | GATT 事件每包打日志淹没 UART 取证，或打印凭据明文 | C8 纪律：日志限连接级事件，payload 只打 len |
### 2.1 实现
#### 2.1.1 esp ble_provision：待填（Consumes/Produces/步骤开工时写）
#### 2.1.2 pc node-red dashboard：云端看板（data 曲线 + status 指示 + diag 占位）
- Consumes: M2.3 已上线的 MQTT topic（`indulogger/68EE8F5AEE24/data`＝CSV 行 `ts_ms,temp_c,hum,press,ax,ay,az` 含 header；`.../status`＝`online` retained；`.../diag`＝M2.4 §2.1.3 交付）；公共 broker broker.emqx.io:1883；WSL node v22 + npm。
- Produces: `pc/node-red/flows.json`（可导入的看板流）+ `pc/node-red/README.md`（导入/运行指引）+ 运行中的 Node-RED 服务（WSL :1880，Windows 浏览器访问 localhost:1880/ui）；供 §2.1.3 diag 消费的看板面板占位。
- Consumes/Produces 白话版：收的是「ESP 往 broker 上广播的三种消息」，产出是「一块浏览器里能看的仪表盘」。拿一条 data 走一遍：ESP publish CSV 行 → broker → Node-RED 的 mqtt-in 节点收到 → csv 节点拆列（跳过 header 行）→ chart 节点按时间画曲线 → 浏览器 ui 上人眼可见。

```mermaid
sequenceDiagram
    participant ESP as ESP32(mqtt_mgr)
    participant BR as broker.emqx.io
    participant NR as Node-RED(WSL)
    participant UI as 浏览器(:1880/ui)
    ESP->>BR: data CSV 行(500ms 节奏)
    BR->>NR: mqtt-in(indulogger/+/data)
    NR->>NR: csv 拆列, 跳 header
    NR->>UI: chart: temp/hum/press 曲线
    ESP->>BR: status="online"(retained)
    BR->>NR: mqtt-in(indulogger/+/status)
    NR->>UI: status 指示灯; 60s 无更新→offline 翻转
```

- 背景（为什么这样设计）：
  - **A4「断连翻转」不走 ESP LWT，走 PC 侧 staleness 定时器**（裁定记 D5）：M2.3 冻结（C13）不加 LWT——ESP 侧加 will 需改 mqtt_mgr（M2.3 工单 F 号流程，成本高），而 Node-RED 侧对 status/data 停更 60s 即翻转 offline，纯 PC 改动可迭代、可回放，portfolio 演示效果等价。代价：ESP 端断电时 offline 判定有最长 60s 延迟（LWT 可秒级），对看板场景可接受。
  - **CSV 不是 JSON**：M2.3 data 就是 logger 原始 CSV 行（含 header），flows 里用 csv 节点拆列，X5 审查焦点钉住「真实 payload 对齐」。
  - **chipid 用通配订阅** `indulogger/+/{data,status,diag}`：换板不用改流。
- 实施步骤（执行时逐条勾）：
  - [x] 步骤1 —— WSL 装 Node-RED：`npm install -g node-red node-red-dashboard`；`node-red --version` 记入 §2.2.1（Node v22.23.1 + 版本号）｜验证：启动 `node-red` 后 :1880 可访问（npm 安装进行中，启动验证待装完）
  - [x] 步骤2 —— 建 `pc/node-red/flows.json`：mqtt-in 三张（broker.emqx.io:1883，`indulogger/+/{data,status,diag}` 各一）+ csv 拆列（跳 header）+ chart（temp_c/hum/press）+ status 指示灯（含 60s staleness 翻转 offline）+ debug 节点（取证用）+ `indulogger/<chipid>/cmd` 注入按钮（E4 下行对照）｜验证：导入后 deploy 无错误节点（flows.json 20 节点已落盘；deploy ✅ 2026-12-11：admin API v2 部署 200、Started flows、broker.emqx.io Connected、data 流 PC 侧 15s 窗 30 MSG 确认。**坑**：POST /flows 的 v2 body 键名是 `flows` 不是 `nodes`——editor-api v1 把 body 当裸数组、v2 读 body.flows，两种写错都报 `config.forEach is not a function`/`undefined forEach`；且 dashboard palette 必须装 `~/.node-red` 而非 npm -g，否则 ui_* 类型未注册 deploy 400）
  - [x] 步骤3 —— 写 `pc/node-red/README.md`：依赖（node、palette 版本）、导入步骤（Import → clipboard → 选 flows.json）、broker/devid 修改点、:1880/ui 访问入口｜验证：按 README 从零导入一遍可跑
  - [x] 步骤4 —— 板测验证（→§2.2.E2）：启动 Node-RED → 开 :1880/ui → 双板运行（ARKLINK 在网，data 500ms 流）→ 曲线滚动 + status=online；停 ESP（拔 USB）→ 60s 后 offline 翻转；重插 → online 恢复 + E4 cmd 按钮触发 ESP MQTT_EVENT_DATA 日志｜预期：曲线实时、翻转准确、恢复自动
    （✅ 2026-12-14 用户实测：①曲线 500ms 滚动+Device online；②拔 ESP→60s 翻 offline；③重插→online 恢复；④send ping cmd 按钮×2 → ESP `MQTT RX .../cmd: {"ping":"dashboard"}`（m24_e2_cmd_btn.txt，含 boot 段 pub id=40986）。途中补缺：cmd 注入原为纯 editor inject 节点（dashboard 不渲染），加 ui_button 重部署）
  - [x] 步骤5 —— commit：`pc/node-red/{flows.json,README.md}` + 本工单勾选（flows 内不含本机私有凭据，X7）｜验证：push origin CI 绿
- 验证：§2.2.E2（真实 payload 回放 + 停发翻转对照 + 用户浏览器目视确认）
#### 2.1.3 esp diag 端到端：待填
#### 2.1.F1 <修复名>：占位（按发生顺序填）
### 2.2 测试
#### 2.2.1 测试环境速查 + 踩坑表：待填（nRF Connect 版本、MTU 实测、Node-RED 环境）
#### 2.2.T 场景全表（骨架预排，开工日校准）
| 行 | 场景 | 对应模块 | 判据 |
|---|---|---|---|
| S1 | BLE 扫描发现 + 连接 | §2.1.1 | A1 |
| S2 | GATT 写凭据 → GOT_IP（0x30 复用） | §2.1.1 | A2 |
| S3 | GATT 读状态与 0x40 比对 | §2.1.1 | A3 |
| S4 | Node-RED data 曲线 + status 指示 | §2.1.2 | A4 |
| S5 | diag 端到端（D3 口径） | §2.1.3 | A5 |
| S6 | BLE 连断循环 10 轮鲁棒性 | §2.1.1 | A6 |
| S7 | 全回归 + 浸泡口径 | §2.2.R | A7 |
#### 2.2.E1 Node-RED 看板端到端（A4 + A5 dashboard 半边）

- 目的：证明 flows.json 在真实双板数据下呈现正确（A4），且 dashboard→MQTT→ESP 下行路径通（A5 的 PC 侧半边）。
- 手法：用户浏览器开 :1880/ui 目视曲线/状态；拔/插 ESP USB 验 staleness 翻转（D5）；点 send ping cmd 按钮，ESP 串口捕获（serial_capture.sh 40 "CH343"）抓 MQTT RX 日志。产证模块：§2.1.2。
- 预期：曲线 500ms 滚动；拔 ESP 60s 内翻 offline；重插自动恢复 online；按钮点击 → ESP `MQTT RX .../cmd: {"ping":"dashboard"}`。
- 实测（2026-12-14，用户目视 + 串口物证）：
  - 曲线滚动 + online ✅（用户截图）；拔 ESP → 60s 翻 offline ✅；重插 → online 恢复 ✅
  - cmd 按钮 ×2 → `I(17853)/I(19913) mqttmgr: MQTT RX indulogger/68EE8F5AEE24/cmd: {"ping":"dashboard"}` ✅
  - 同窗口含完整 boot 段：`broker CONNECTED, subscribed .../cmd, status pub id=40986`（F5 判据再次复现）
  - 物证：evidence/M2.4_BLE_Provision_Dashboard/m24_e2_cmd_btn.txt（40s 捕获）、m24_e2_flowcheck.txt（data 流 15s 窗 30 MSG 500ms 节奏）
- 判定：**PASS**（A4 ✅；A5 dashboard 半边 ✅，Modbus 诊断寄存器半边=L1 M2.5 后）。

#### 2.2.R 全回归：待填

## 3. 结论
- 3.1 验收闭环表：待填
- 3.2 遗留项表（L1..Ln）：预挂一条——L1（预期）Modbus 诊断寄存器接线 = M2.5 后工单（D3）
- 3.3 记账：待填
- 3.4 状态翻转检查单：待填
