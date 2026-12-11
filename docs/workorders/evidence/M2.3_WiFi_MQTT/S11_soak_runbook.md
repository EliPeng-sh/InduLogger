# M2.3 S11 浸泡「待板启动包」(soak runbook)

> 性质：执行辅助文档（非工单、非证据）。判据**引用** M2.3 工单已冻结的 S11 行
> （`docs/workorders/20261203_M2.3_WiFi_MQTT_Incomplete.md` §2.2.T S11），不新增判据。
> 状态：待板（阻塞项 = WiFi 凭据注入，即 S4）。2026-12-11 由 M2.3 会话预写。
> 产物落盘位置：本目录（`docs/workorders/evidence/M2.3_WiFi_MQTT/`），命名见 §5。

## 1. 前置条件（缺一不开跑）

| # | 检查项 | 确认方式 | 对应工单 |
|---|---|---|---|
| P1 | WiFi 凭据已注入 ESP（NVS 已存） | STM32 console 敲 `wifi <ssid> <pass>` → `[comm] wifi cfg sent` → ESP 日志 `GOT_IP` / `wifi:state: run` | S4（§2.1.2 步骤3） |
| P2 | MQTT 已 online | ESP 日志 `MQTT_EVENT_CONNECTED` + PC `mosquitto_sub -h broker.emqx.io -t 'indulogger/#' -v` 看到 `.../status` = `online` | S5（A2） |
| P3 | SNTP 已同步且 TIME_SET 落 RTC | ESP 日志 `SNTP synced`；STM32 日志 `TIME_SET unix=...` + `TIME_SET -> RTC ok` | S6（A3） |
| P4 | 双端链路健康基线 | 双端串口各 ≥2 个 10s 统计行：STM32 `tx/acked` 增长、`retry=0 crc=0` 增量；ESP `tx=...acked=...` 全 acked | E2 基线口径 |
| P5 | 浸泡起点墙钟记录 | 记录开始时刻（手机/PC 墙钟）写入产物头 4 行元数据 | 取点 t=0 |

前置四步（P1→P2→P3）即工单 S4-S6 联调路径；**浸泡与 S4-S6 一次串起来做**：
凭据注入后不拔电，直接进入浸泡窗口——物证一次抓齐（E1 升级复用同一窗口）。

## 2. 串口捕获设置（双端并行，全程不中断）

`scripts/serial_capture.sh [秒] [名字匹配] [Windows输出文件]`。浸泡 ≥4h = **14400s 起**
（建议 16000s 留余量）。两个窗口**先各自起捕获，后做 P1 注入**（P1 之后不再碰 COM 口）。

| 端 | 名字匹配（防 COM 漂移） | 输出文件 | 坑位提示 |
|---|---|---|---|
| STM32 (ST-LINK VCP) | `"Virtual COM Port"` | `C:\temp\s11_stm32_4h.txt` | 开 VCP 会重放旧缓存尾巴——读文件先核对 `up=`/墙钟连续性（坑 28） |
| ESP (CH343) | `"CH343"` | `C:\temp\s11_esp_4h.txt` | 开口本身触发 POWERON 复位（坑 35③）→ **先起 ESP 捕获（让复位发生在窗口起点）→ 再起 STM32 捕获 → 等 1 min 双端稳定 → 做 P1 注入** |

- 端口名实测会漂（CH343→COM5、VCP COM13→COM17），一律名字匹配。
  （2026-12-11 用户核对：台架**无 CH341**——早前观测的 CH341/COM6 属误配，勿按它匹配。）
- 捕获中途日志"消失"先怀疑工具（坑 35②）：重抓对照，勿轻断固件死。
- 浸泡期间**禁止**烧录/重插 USB/碰 COM 口（任何一次都会毁掉零 iwdg 判据）。

## 3. 取点计划（0h / 1h / 2h / 4h）

取点动作全部**只读串口文件**（`tail`/`Select-String`），不碰板：

| 时刻 | 动作 | 记什么 | 落盘 |
|---|---|---|---|
| t=0h | 记元数据 | 墙钟起点、双端固件身份（STM32 boot 横幅 / ESP `App version`）、ESP `chipid`（MAC） | `s11_meta.md` 头部 |
| t=1h | 取点1 | ① STM32 每小时 `TIME_SET unix=...` 行（SNTP 重校准事件=NTP 真值锚点）；② 双端 10s 统计行增量（retry/fault/crc/evd/rmm）；③ ESP `row dropped` 计数增量；④ ESP `SNTP synced` 是否如期每 1h | 各自追加 `s11_meta.md` 取点节 |
| t=2h | 取点2 | 同上 + ⑤ ESP 退避/重连日志有无异常风暴（X5） | 同上 |
| t=4h | 取点3 + 收尾 | 同上 + §4 判定表逐项打勾 + 双端捕获窗口结束落盘 | 判定表写 `s11_meta.md` |

**已知缺口（2026-12-11 用户批准增量，两处均已实现，待板窗口烧录生效）**：
- **LSI 漂移精确值（X1）**：console 已加 `time?` 命令（读 `rtc_get_unix()`+backup_valid，
  STM32 零告警构建过）——t0/t1h/t2h/t4h 各敲一次，`RTC unix` 对照墙钟即精确漂移。
- **NVS 计数（X7 运行时）**：ESP 已加 `nvs_get_stats` 打印挂 0x31 GET 分支（只读不写，
  ESP 构建过）——每次 `wifi?` 同步输出 `NVS stats used/free/total`，t0 与 t4h 的
  used_entries 必须相等（J4 直接证据）。

**X1 漂移口径（补充公式，2026-12-11 会话）**：`drift(t) = RTC unix − 墙钟 unix`（time? 取点时同分钟双取）。
SNTP 每小时校准把 drift 拉回 ≈0，故漂移证据 = 各取点 drift 的**锯齿序列**（相邻取点 drift 差值 =
校准间隔内 LSI 累积漂移，标称 ±2% ≈ 每 h ±72s 上限）；J3 只要求序列完整被记录，数值不设 PASS 线。

## 4. PASS/FAIL 判定表（照抄 S11 行 + X1/X7 挂接，不新增判据）

| # | 判据（=S11 行冻结口径） | 怎么算 PASS | 怎么算 FAIL | 证据指针 |
|---|---|---|---|---|
| J1 | 零 iwdg 复位（≥4h） | 浸泡窗口内 STM32 捕获**无 boot 横幅/复位打印**（串口连续性即证）+ 结束后 10s 统计 `fault` 增量=0 | 出现任何 boot 横幅或 fault 增量>0 | `s11_stm32_4h.txt`（拷入 evidence 后以此名为准，见 §5） |
| J2 | M2.1/M2.2 回归全绿 | 浸泡结束跑 `cmake + ctest`（13 套件含 comm_cfg/sntp_gate）+ `make -j4` 零告警 | 任一红 | ctest 输出拷 `s11_ctest.txt` |
| J3 | X1 漂移记录 | 4h 内每小时 TIME_SET 事件齐（≥3 次）且逐时取点表已填 | 校准事件缺失/断档 | `s11_meta.md` 取点节 |
| J4 | X7 NVS 计数不变 | 降级口径：t0/t4h `wifi?` 凭据一致 + 无 NVS 写痕迹 | 凭据丢失或出现周期写 | `s11_meta.md` X7 节 |
| J5 | 全程 MQTT/链路存活 | ESP `acked` 单调增、`row dropped` 增速与 offline 时段一致；无断线风暴 | 长时间静默/风暴 | `s11_esp_4h.txt` |

边界情况归属：捕获工具断流（坑 35②）→ 重抓续窗口，时间轴以双端日志交叉核对，
不影响 J1；浸泡中途人为碰板 → 该窗口作废重跑。

## 5. 产物文件名约定（对齐 evidence 命名规则：意图在前、数据在后）

落盘时把 §2 的临时文件拷入本目录并按此重命名：

| 产物 | 文件名 |
|---|---|
| 取点与判定记录 | `s11_meta.md`（本文件追加「实测记录」节） |
| STM32 全程串口 | `run01_soak4h_stm32_uart.txt` |
| ESP 全程串口 | `run01_soak4h_esp_uart.txt` |
| 回归输出 | `run01_soak4h_ctest.txt` |

`runNN` 递增（作废窗口不删文件，改名 `runNN_aborted_*` 留痕）。
