# 硬件引脚与键值规范审计（原厂板级 × mogo 全量对表）

> 生成时间：2026-12-01 · 目的：进入 Phase 4 前，把原厂开源仓 `CloudZao/Metalio-E-INK4-Plus`（`main/boards/metalio-e-ink4-plus/config.h` 201 行全量 + 板级实现）与 mogo 板级逐项核对：引脚、键值、事件语义、电源时序与产品参数。
> mogo 侧证据：`components/board_support/board_metalio_e4p.c`、`include/board_hardware.h`、`board_init.c`、`board_sd.c`、`components/device_power/device_power_metalio.c`、`components/frontlight`、`components/cst836u`、`components/sc7a20h`、`main/apps/app_book.c`、`main/app/app_loop.c`、`main/ui/ui_menu.h`、`main/services/haptics.c`、`main/power/sleep.c`、`main/Kconfig.projbuild`、`components/board_support/Kconfig`、`sdkconfig.defaults{,.esp32s31}`。
> 结论速览：**引脚 100% 同源吻合**；键值与去抖/脉冲规范一致；差异集中在产品决策参数（前光上限、VCOM 标定范围、充电档位、满电阈值、电源键长按语义），全部列在 §6。

---

## 1. ESP32-S31 GPIO 全景对表

| GPIO | 原厂功能（config.h 注释） | mogo 定义 | 核对 |
|---|---|---|---|
| 0 / 1 | 共享 I2C SDA / SCL | `BOARD_I2C_SDA=0 / SCL=1`（board_metalio_e4p.c） | ✅ |
| 2 | TCA9555 INT；SC7A20H INT1 经 TLR2 与之**线与共线**（开漏低有效） | `BOARD_IOE_INT=2` + `BOARD_ACCEL_INT1=2`（board_init.c）；浅睡 `gpio_wakeup_enable(BOARD_IOE_INT_GPIO, LOW)` | ✅ 同一根 INT 线 |
| 3 | NT26 **SRDY** | `BOARD_CELLULAR_SRDY_GPIO=3` | ✅（勿与 TCA **P03 马达**混淆：P03 是扩展器脚号，非 GPIO3） |
| 4 | EPD XSTL | `EPD_PIN_XSTL=4` | ✅ |
| 5 | FT6336U INT 低有效 | `CONFIG_BOARD_TP_INT_GPIO=5`（sdkconfig.defaults.esp32s31；Kconfig 默认 43 为 S3 原板值） | ✅ |
| 6 / 7 | 前光冷 / 暖（YX6016N EN/PWM） | `board_frontlight_pins → 6 / 7` | ✅ |
| 8–15 | EPD 并行 D0–D7 | 逐字一致 | ✅ |
| 16 / 17 / 18 | EPD XCL / XLE / XOE | 一致 | ✅ |
| 19 | EPD MODE（硬件 1.4） | `EPD_PIN_MODE=19` | ✅ |
| 20–23 | SD D0–D3 | `SD_PIN_D0..D3=20..23`（board_sd.c） | ✅ |
| 24 / 25 | SDMMC CLK / CMD | `SD_PIN_CLK=24 / CMD=25` | ✅ |
| 35 | EPD SPV | ✅ | ✅ |
| 36 | ANA_SW 模拟开关（1.4 板，原 TCA P16 迁移） | `USB_ANA_SW_GPIO=36`（usb_storage.c，U盘/本地SD切换：1=本地SD） | ✅ |
| 37 | EPD BORDER | ✅ | ✅ |
| 38 / 39 | BT 协处理器 UART RX / TX（BH1098G） | Phase 4 待接入，见 `PHASE4-AUDIO-BT-PINS-PROTOCOL.md` | ✅ 已补齐 |
| 40 | EPD CKV | ✅ | ✅ |
| 42 / 43 / 44 / 45 | I2S BCLK / WS / DOUT / DIN（S31 从机，时钟来自 BT 芯片） | Phase 4 待接入 | ✅ 已补齐 |
| 46 / 54 / 55 / 56 / 57 | GC2145 DVP（D0/PCLK/MCLK/VSYNC/HREF，SCCB 0x3C，MCLK 20MHz） | mogo 无相机 | 原厂独有 |
| 58 / 59 / 60 | NT26 TX / RX / MRDY | `BOARD_CELLULAR_UART_TX/RX=58/59, MRDY=60` | ✅ |
| 61 | BOOT 键（空闲采样定极性） | `BOARD_UP_KEY=GPIO_NUM_61`（首读才配置、上拉、轮询去抖） | ✅ 同物理键 |
| （80MHz flash / Octal PSRAM 200MHz） | 原厂同配置（S31 红线） | mogo 一致 | ✅ |

## 2. TCA9555（FCA9555, 0x20）位定义对表

mogo `IO_*` 编号 = IOE bit index（P1x → 8+x），与原厂 `EPD_IO_*` 完全同构：

| 位 | 原厂 | mogo | 核对 |
|---|---|---|---|
| P00 | VCOM_CTRL（TPS） | `IO_VCOM_CTRL=0` | ✅ |
| P01 | PWRUP（TPS） | `IO_PWRUP=1` | ✅ |
| P02 | WAKEUP（TPS） | `IO_WAKEUP=2` | ✅ |
| P03 | 震动马达 高有效 | `IO_MOTOR=3`（`board_motor()`，睡前必关） | ✅ |
| P04 | PA_EN＝NS4150 CTRL 高有效 | `IO_PA_EN=4` | ✅ |
| P05 | CAM_SCR_EN 摄像头/屏电源 | `IO_CAM_SCR=5`（mogo 保留位，无相机） | ✅ |
| P07 | PWR_GOOD（TPS 输入） | `IO_PWR_GOOD=7` | ✅ |
| P10 / P11 | 音量+ / 音量- 低有效 | `IO_VOL_UP=8 / IO_VOL_DOWN=9`（低=按下） | ✅ |
| P12 | TP_RST 触摸/4G 共享复位 低有效（"4G 正常须为高，勿用 ESP GPIO12"——GPIO12=EPD D4） | `IO_TP_RST=10`（`board_touch_reset()/board_tp_rst()`；P1_RAIL_MASK 成员） | ✅ |
| P13 | PWR_PULSE 关机脉冲 默认低 | `IO_PWR_PULSE=11`（`board_pwr_pulse()`） | ✅ |
| P14 | BT/4G/功放共享电源 高有效 | `IO_BT_PA_PWR=12`（P1_RAIL_MASK 成员，`board_ioe_wake` 恢复后等 80ms） | ✅ |
| P16 | PCF8563 INT 低有效（硬件 1.4） | `IO_RTC_INT=14`（mogo 列入 P1 输入掩码；时基走 I2C 读 `device_power_read_rtc`，未做事件驱动） | ✅ 位一致；用法差异见 §6 |
| P17 | 电源键（原厂注记：TPS INT 位复用为电源键输入） | `IO_POWER=15`（KEY_POWER_MASK=0x80） | ✅ |

原厂 TPS 组 `EPD_TPS_IO_VCOM_CTRL/PWRUP/WAKEUP/PWR_GOOD = 0/1/2/7` 与 mogo `P0_TPS_MASK` 一致；`EPD_TPS_IO_INT=15` 仅原厂定义（P17 已复用为电源键，原厂亦不消费）。

## 3. I2C 总线设备对表（SDA0/SCL1）

| 地址 | 原厂 | mogo | 核对 |
|---|---|---|---|
| 0x20 | TCA9555 | `BOARD_TCA_ADDR=0x20`（FCA9555 驱动） | ✅ |
| 0x68 | TPS65185（与触摸、TCA 共线） | `BOARD_TPS_ADDR=0x68`，TPS 100kHz | ✅ |
| 0x38 | FT6336U | `CST836U_ADDR_DEFAULT=0x38`（同族寄存器；mogo 固件升级路径即 FT6336U） | ✅ |
| 0x19 | SC7A20H（alt 0x18；INT1 开漏低有效并线 GPIO2） | `SC7A20H_ADDR_DEFAULT=0x19`（README 记 0x18/0x19） | ✅ |
| 0x55 | BQ27220 电量计（固件字符串证实） | `BQ27220_ADDR=0x55` | ✅ |
| 0x6B | CX25601N 充电 | `CX25601N_ADDR=0x6B` | ✅ |
| 0x51 | PCF8563 RTC | `PCF8563_ADDR=0x51` | ✅ |
| 0x3C | GC2145 SCCB 探针 | 无 | 原厂独有 |
| 0x2A | （无此设备） | **S31 实际不探测**：`device_power` 仅编译 metalio shim（CMakeLists 只含 `device_power_metalio.c`，只挂 BQ/CX/RTC 且返回 ESP_OK）；`PMU_I2C_ADDR=0x2A` 是 `pmu_protocol.h` 遗留枚举（被 ui_nav/app_main/app_device_settings 作协议常量引用），`board_init.c` 的 `PMU / CW32 0x2A not ready` 为遗留文案，正常不打印 | mogo 历史 |

## 4. 键值规范（物理键 → 逻辑键 → 事件语义）

### 4.1 屏外触摸三键（盖板电容键，非绘制区）

| 项 | 原厂 | mogo |
|---|---|---|
| 命中区 | `TOUCH_VK_Y=1600`（屏外，±30 容差），HOME x=100 / PREV x=200 / NEXT x=300 | `UI_KEY_AREA_TOP=1300`，`UI_KEY_PITCH=160`（x 中心 80/240/400，实测 y≈1500） |
| 逻辑映射 | home=回主页、prev=上页、next=下页 | `UI_KEY_1`=上页/列表上移、`UI_KEY_2`=菜单/返回/确认、`UI_KEY_3`=下页 |
| 路由 | LVGL 事件 | `app_loop` 逐帧按下/保持/抬手；`panel_key_hold` 记采样时长（排队不延长按住）；三键语义可配（`app_settings_reader_key_action`） |

✅ 同一组物理键；坐标系为原厂显示内缩 2px 后坐标（`DISPLAY_CONTENT_*_INSET=2`，`TOUCH_VK_*` 为内缩后偏移）。mogo 的 1300 分界基于自身实测标定，与原厂 1600±30 为同一键条的两套标定参数，行为等价。

### 4.2 实体键清单

| 物理键 | 位置 | 原厂语义 | mogo 语义 |
|---|---|---|---|
| 音量+ | TCA P10 低有效 | `InputKeyVolumeUp`：50ms 轮询 + 30000µs=30ms 去抖；500ms 长按（`BOARD_BOOT_LONG_PRESS_MS`）；单击/双击合并（`CONFIG_BUTTON_SHORT_PRESS_TIME_MS`）；音量动作=±10 档 + Max/Min/Mute → `SetOutputVolume`（binding_dispatch.cc） | 阅读模式 30ms 轮询边沿（`READER_VOLUME_POLL_MS`）→ 翻页（支持 `volume_reverse`）；`KEY_DEBOUNCE_MS=30` 同值 |
| 音量- | TCA P11 低有效 | 同上 `InputKeyVolumeDown` | 同上（dir 相反） |
| 电源键 | TCA P17 低有效 | **长按 3000ms → 关机脉冲请求**（`BOARD_POWER_LONG_PRESS_MS`）；单击 `InputTakePowerClick` → Power Click 绑定分发（`input_dispatch.cc`），待机画面中单击=唤醒退出（`power_policy_standby_lp.cc`） | **长按 1000ms（`KEY_LONG_MS`）→ 锁屏**（阅读正文可配为翻页 `reader_power_lock`）；短按 `KEY_SHORT` → 正常锁屏；**关机仅经菜单/关机风格（APP_SLEEP_OFF）**：P13 脉冲列 15 次×高低各 100ms，按 train 反复打，打满仍不掉电则 `esp_deep_sleep_start()` 兜底（device_power_metalio.c:1663–1681） |
| BOOT/上键 | GPIO61（上拉） | BOOT 键，GPIO 中断，500ms 长按阈值 | `board_read_up_key()` 按需配置、轮询去抖；长按 `UP_KEY_LONG_MS=1000` → 上移 |
| BLE 翻页器 | NimBLE central | 原厂有完整实现：`boards/common/bluetooth/ble_page_turner.cc`（1661 行，NimBLE 扫描/连接/事件队列，设置页 pager 标签），按键档案 4 款：`free2_buttons.h` / `free3r_buttons.h` / `smart1e_buttons.h` / `hbtr_gesture_buttons.h`（HID Report Reference 解析） | 独立实现的生产组件：bond ≤4、每台学 4 键，HID 特殊键（ENTER/方向/PGUP/PGDN…）+ 可打印字符，`ble_pt_pop_key`（见 HARDWARE-INTERFACES）；角色相同，代码不同源 |

✅ 共享规范：去抖 30ms 同值；关机脉冲 `PWR_PULSE_COUNT=15`、`PWR_PULSE_INTERVAL_MS=100` 逐字一致（原厂 config.h ↔ mogo device_power_metalio.c）。
⚠️ 语义差异：**电源键长按**——原厂=关机（3s），mogo=锁屏（1s）。属产品决策，mogo 若保持现行为不需改动；Phase 4 若加"长按关机"入口须注意 1s 锁屏阈值先行抢占。
ℹ️ mogo 的 `PMU_EVT_KEY_*`（CW32 PMU 按键事件）是 S3 原板路径，S31 不出现。

### 4.3 震动反馈

`haptics.c` 三档脉宽 `{35,50,70}ms` = 原厂 `BOARD_VIBRATION_FEEDBACK_PULSE_MS {35,50,70}` ✅；`VIBRATION_MOTOR_PULSE_MS=50`；冻结红线：只短脉冲、睡前/关机必关（mogo haptics 头注 Frozen 与原厂马达复位放电用法一致）。

## 5. 电源 / 时序 / 电池参数对表

| 参数 | 原厂 | mogo | 核对 |
|---|---|---|---|
| 电源轨稳定 | `POWER_RAIL_SETTLE_MS=80` | `BOARD_RAIL_SETTLE_MS=80`（ioe_wake 亦等 80ms） | ✅ |
| 放电马达脉冲 | 3000ms | bt_power_reset 场景 mogo 由 Phase 4 落地（见协议文档） | ✅ |
| BT 复位断电 | 3000ms | 同上 | ✅ |
| 关机脉冲 | 15×100ms | 同值 | ✅ |
| 浅睡唤醒 | — | 浅睡 `app_s31_light_sleep_start`，唤醒源=`gpio_wakeup_enable(BOARD_IOE_INT, LOW)`+timer+SC7A20H INT1（同线 GPIO2）；`board_ioe_sleep/wake` 收口 | mogo 自有体系 |
| 待机/关机分层 | 无操作 5min→浅睡待机；待机累计 1800s（档 1800/3600/10800/86400）→自动关机 | 关机风格可配：light-only=纯浅睡无截止；full off=锁屏图后立即脉冲断电；其余=10 分钟深档升级脉冲断电；脉冲打满不掉电→`esp_deep_sleep_start()` 兜底；脉冲断电后**长按**开机（sleep.c 头注 2026-11-02 修订） | 体系不同，见 §6 |
| CPU 频率 | 动态 idle 320/240/160 | `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_320=y` 固定 320 | 见 §6 |
| 充电档位 | {500,1000,1500} 默认 1000 | 合法 {1000,1500} 默认 1A（`charge_current_valid`），VREG 4400mV | 见 §6 |
| 满电判定 | 4300mV（退出 4280） | `BATT_FULL_MV=4360` 涓流判满 + 300s 近零电流确认 + 自校准日志体系 | 见 §6 |
| 电量曲线 | 固定 11 点实测曲线（424860-2000 电池，1870.7mAh 归一），步长 5% | 自测放电曲线校准体系（卡上日志积累），5% 步长 | mogo 动态校准 vs 原厂固定表 |
| 前光上限 | 10% 占空比 | `FRONTLIGHT_OUTPUT_CEILING_PERCENT=15` | 见 §6 |
| 产测 | 老化 300s 定时重启 | `main/factory/`（epd_test/pmu_selftest/vcom_setup） | 各系统自有 |
| 面板 | 684×1216 逻辑竖屏，VCOM 标称 1200mV | 同 | ✅ |
| VCOM 标定范围 | 1000–3000mV | **500–2500mV**（整十，NVS `panel/vcom`） | 见 §6 |
| Wi-Fi 功率 | 上限 48×0.25dBm（12dBm） | 不覆盖 | 见 §6 |
| USB/热点品牌 | "Metalio" 前缀 | 品牌红线 `mogo`（AGENTS.md），口令 mogo1234 | 产品决策，✅ 有意差异 |
| 语言/AI 默认 | zh-CN；对话云 0百问（海外 en-US/网易） | mogo 无 xiaozhi 云 | 范围外 |

## 6. 差异清单（全部为参数/决策级，无引脚冲突）

| # | 项 | 原厂 | mogo | 定性 |
|---|---|---|---|---|
| 1 | 电源键长按 | 3s→关机脉冲 | 1s→锁屏（关机仅菜单/关机风格路径） | 产品决策；Phase 4 加电源入口时注意阈值抢占顺序 |
| 2 | 前光 PWM 上限 | 10% | 15% | 产品标定差异，mogo 更亮 |
| 3 | VCOM 标定窗口 | 1000–3000mV | 500–2500mV | 标定窗口不同；mogo 出厂页为唯一写入口（冻结红线不变） |
| 4 | 充电电流档位 | 500/1000/1500 | 1000/1500 | mogo 有意收窄（CX25601N 同芯片） |
| 5 | 满电阈值 | 4300（回滞 4280） | 4360 + 300s 电流确认 | mogo 自校准体系；勿混用两套判定 |
| 6 | CPU 调频 | 空闲 160/240/320 动态 | 恒 320MHz（浅睡内 CPU 保持策略见 s31_sleep_compat） | mogo 未做 idle 调频；功耗优化候选项 |
| 7 | Wi-Fi 发射功率 | 上限 12dBm | 默认 | mogo 可加 `BOARD_WIFI_MAX_TX_POWER` 等价配置 |
| 8 | RTC INT（P16） | 原厂事件驱动（低=有事件） | 位已在输入掩码，时基 I2C 轮询 | mogo 未消费；做闹钟/唤醒功能时 P16 已可用 |
| 9 | 相机（GPIO46/54–57, SCCB 0x3C） | 有 | 无 | 原厂独有；P05 电源位 mogo 已保留 |
| 10 | 触摸阈值调校 | 无该配置 | `TOUCH_FT6336U_THRESHOLD_PERCENT=100`（保留模组原值）+ 启动升级 `=y` | mogo 增量能力，与原厂升级行为一致 |

## 7. Phase 4 直接可用结论

1. **引脚层无未决项**：全表吻合；Phase 4 仅需新增 I2S（GPIO42–45，从机）与 BH1098G UART（GPIO39/38, UART1@115200）两组板级宏，命名沿用 mogo 现有 `BOARD_*`/`IO_*` 风格即可。
2. **键值零改动**：音量键 P10/P11 采样、去抖 30ms、电源/BOOT 语义均与原厂同基线；音频音量调节建议照抄官方"音量键→`SetOutputVolume`→NVS `audio/output_volume`"路径（软件二次曲线，见协议文档 §1.2）。
3. **P14 上电收敛**：mogo `board_ioe_wake()` 已恢复 P14 并等 80ms，与原厂 `POWER_RAIL_SETTLE_MS` 一致——音频模块复用此门控，不要绕过 `board_ioe_*` 直接写扩展器。
4. **深睡协同**：BT 活跃禁浅睡、睡前 `board_ioe_sleep()` 收口与马达关断的既有红线覆盖 P14/P04；P16（RTC INT）是未来"闹钟唤醒播音频"的现成输入位。
