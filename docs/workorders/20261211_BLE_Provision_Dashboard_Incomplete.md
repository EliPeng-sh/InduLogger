# BLE_Provision_Dashboard 工单（M2.4）
> 状态: Incomplete ｜ 创建: 2026-12-11 ｜ 关联: docs/specs/indulogger-design.md（§9 ESP 软件架构 / §12 云端与演示 / §14 里程碑 W4 行）；前置工单=docs/workorders/20261203_M2.3_WiFi_MQTT_Incomplete.md（M2.3，进行中）
> 命名规则: YYYYMMDD_功能_完成状态.md，状态只经改名翻转
> 状态变更: 2026-12-11 创建（Incomplete）——**本文件是预研骨架：判据冻结，§2 实现与测试留空，待 M2.3 收口后开工**
> ⚠ 开工闸门：M2.3 工单改名 Complete（S4-S6 联调 + S11 浸泡收官）之前，本工单不进入实现。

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

### 2.0 全局约束与审查焦点：待填（开工日从 M2.3 §2.0 沿用 + 本工单新增）
### 2.1 实现
#### 2.1.1 esp ble_provision：待填（Consumes/Produces/步骤开工时写）
#### 2.1.2 pc node-red dashboard：待填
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
#### 2.2.E1 <实验名>：待填（实验编号发生时分配，不得预留）
#### 2.2.R 全回归：待填

## 3. 结论
- 3.1 验收闭环表：待填
- 3.2 遗留项表（L1..Ln）：预挂一条——L1（预期）Modbus 诊断寄存器接线 = M2.5 后工单（D3）
- 3.3 记账：待填
- 3.4 状态翻转检查单：待填
