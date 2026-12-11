# S11 Soak run01 — meta

- 启动（P5 起点墙钟）：2026-12-11 15:11:00 local (UTC+8) / 07:11:00Z
- 窗口：16000 s 双端（≈4h27m，预计结束 ≈19:38 local）
- 产物：C:\temp\s11_stm32_4h.txt → run01_soak4h_stm32_uart.txt；C:\temp\s11_esp_4h.txt → run01_soak4h_esp_uart.txt
- 前置：P1 凭据注入 ✓（E3，NVS 存 ARKLINK）；P2 MQTT online ✓；P3 SNTP→RTC ✓（E3 backup_valid=1）；P4 双端健康基线 ✓（s11_verify_esp.txt / s11_verify_stm32.txt：NVS stats used=138 free=618 total=756 t0 基线；RTC unix=1796972994 backup_valid=1）
- 浸泡纪律：窗口内禁止烧录/重插/碰 COM/改路由器
- 取点计划（只读已落盘文件不可行——文件窗口结束才落盘；降级口径：结束时一次性核对全程序列）：0h/t4h 各一次 `wifi?`（NVS stats）+ `time?`（RTC unix）经 console 注入，注入会短暂占用 COM 但不关捕获口
- 判定：J1 零 iwdg / J2 ctest+make 绿 / J3 每小时 TIME_SET 齐 / J4 NVS 计数不变（t0=138/618/756）/ J5 MQTT 存活
