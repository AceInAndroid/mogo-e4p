# Phase 4 前置资料：音频引脚与 BH1098G 协议（原厂板级代码补齐）

> 生成时间：2026-12-01 · 目的：补齐 `AUDIO-BT-REFERENCE.md` §5 的未知项 1–4，作为进入 Phase 4（音频+蓝牙开发）的引脚与协议依据。
> 证据来源：**Metalio 原厂开源仓** `https://github.com/CloudZao/Metalio-E-INK4-Plus`（浅克隆于 `/tmp/metalio-refs`，本文以 `main/...` 相对路径引用），与官方固件 2.0.85 逆向字符串互相印证。
> 芯片型号说明：原厂源码中**未出现"BH1098G"字样**（对协处理器一律以"蓝牙芯片"称呼）；型号为本机确认信息。以下 AT 指令集、引脚、时序全部来自原厂代码实证，对该芯片适用。

---

## 1. I2S 音频总线（S31 ↔ BH1098G）

来源：`main/boards/metalio-e-ink4-plus/config.h`（"音频与蓝牙"节）+ `main/boards/common/audio/bluetooth/bt_audio_codec.cc`。

| 信号 | GPIO | 方向 | 说明（原厂注释） |
|---|---|---|---|
| I2S BCLK | **GPIO42** | 输入（S31 从设备） | "主控为从设备，时钟由蓝牙芯片提供" |
| I2S WS | **GPIO43** | 输入 | 帧同步，同样来自 BH1098G |
| I2S DOUT | **GPIO44** | 输出 | 主控→喇叭（经 BH1098G 转发/直出） |
| I2S DIN | **GPIO45** | 输入 | 麦→主控 |
| MCLK | **无** | — | `std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED`，物理上无 MCLK 线 |

### 1.1 端口层配置（`bt_audio_codec.cc` BTAudioCodecDuplex）

```c
i2s_chan_config_t：I2S_ROLE_SLAVE, dma_desc_num = 4 (kBtDmaDescNum)
i2s_std_config_t：
  sample_rate_hz = 16000（输入/输出同率，config.h: AUDIO_INPUT/OUTPUT_SAMPLE_RATE）
  mclk_multiple = I2S_MCLK_MULTIPLE_256（从模式下仅参数占位）
  data_bit_width = I2S_DATA_BIT_WIDTH_32BIT
  slot_mode = I2S_SLOT_MODE_STEREO, slot_mask = I2S_STD_SLOT_BOTH
  ws_width = 32bit, ws_pol = false, bit_shift = true, left_align = true
  bit_order_lsb = false, big_endian = false
输入通道：input_channels_ = input_reference_ ? 2 : 1  → 双声道采集 = 麦克风 + 回声参考
```

要点：
- **S31 是 I2S 从设备**，BCLK/WS 全部由 BH1098G 驱动。mogo 新增音频时**不能主动产生时钟**；BH1098G 断电（P14 低）期间 I2S 无时钟，`i2s_channel_read/write` 会阻塞，必须先走电源门控（见 §4）。
- 32bit 槽宽、16kHz 双声道：每声道有效样本在 32bit word 内（软件音量按 16bit 域缩放，见 §1.2）。
- 采集自带**回声参考通道**（2ch），官方 AI 语音链路（AEC）直接消费 ch0=mic、ch1=ref。

### 1.2 音量模型（软件音量，无硬件音量寄存器）

```c
gain = pow(volume/100.0, 2) * 65536     // 二次曲线
NVS 命名空间 "audio"，键 "output_volume"，默认 SetOutputVolume(80)
```

功放使能（PA）：TCA9555 **P04 → NS4150 CTRL，高有效**（config.h 注释"功放使能（NS4150 CTRL）"）。原厂封装为 `BluetoothAudio_SetPa(bool)` → `epd_board_adapter_pa_set()`；开机初始化先 `SetPa(false)` 防爆音。

---

## 2. BH1098G 控制 UART（原厂称"VCOM"，与屏 VCOM 无关）

来源：`config.h` + `main/boards/common/audio/bluetooth/simple_uart.hpp` + `bluetooth_audio.cc: BluetoothAudio_Init`。

| 信号 | GPIO | 说明 |
|---|---|---|
| S31 TX → 芯片 RX | **GPIO39** | config.h 注释"主控 UART TX → 蓝牙芯片，AT 控制" |
| S31 RX ← 芯片 TX | **GPIO38** | |

端口参数（`simple_uart.hpp::begin`，注释"对齐 397 SimpleUart"）：
- 端口号 **UART_NUM_1**，波特率 **115200**，8N1，无硬件流控（TX/RX 两根线，无 RTS/CTS）
- `uart_driver_install(rx=RX_BUFFER_SIZE, tx=TX_BUFFER_SIZE, queue=10)`，独立接收任务 `uart_rx_task`（4096B, prio 10）
- 命令事务用**递归超时互斥锁** `commandMutex()` 串行化；多消费方（模式控制、校准存储、诊断）经 `registerCallback/registerObserver` 分发

⚠️ 与 4G 模组区分：**`AT+CFUN/AT+EC*/AT+CEREG/AT+CSQ…` 属于移远 NT26 4G 模组**，走独立 UART（`NT26_TX=GPIO58 / NT26_RX=GPIO59 / MRDY=60 / SRDY=3`，`uart_eth_modem.cc`）。BH1098G 的指令集只到 §3 为止，勿混淆。

---

## 3. BH1098G AT 指令集（完整提取）

来源：`main/business/bluetooth/bluetooth_control.cc/.h`（602 行全量）、`bluetooth_audio.cc`、`panel_calibration_storage.cc`。行终止符 `\r\n`（`AT+SHORTCUT=` 用 `\r`）。

### 3.1 模式 = 整机蓝牙拓扑定义

`bluetooth_control.h`：`enum class BtMode : uint8_t { kNone=0, kMode1, kMode2, kMode3, kMode5=5 }` —— **无模式 4**。

| 模式 | UI 名称/描述（lang_home.cc 原文） | 前置命令 | 模式命令 | 成功应答 | 电源需求 |
|---|---|---|---|---|---|
| 1 | "本机音频"·"使用本机麦克风和扬声器" | `AT+RX=2` →等 700ms | `AT+MODE=1` | 含 `SET MODE 1`（后随空格/行尾） | 共享轨常供 |
| 2 | "蓝牙发送"·"连接蓝牙音箱或耳机播放声音" | `AT+TX=1` | `AT+MODE=2` | `SET MODE 2` | 同上 |
| 3 | "蓝牙接收"·"接收手机等设备播放的声音" | `AT+RX=1` | `AT+MODE=3` | `SET MODE 3` | **`PowerNeed::BtAudio` 跨页面持有** |
| 5 | "蓝牙键盘与语音"·"向连接设备发送按键和语音" | 无 | `AT+MODE=5` | `SET MODE 5` | 共享轨常供 |

- 应答中的 `SET MODE n` 行同时驱动状态机（`HandleLineLocked` 解析后置 `s_mode`、清连接态）。
- 任何应答行含 `ERROR` 或 `FAIL` → 本次配置判失败（`bluetooth_audio.cc::OnUartData`）。
- `RECONNECT` 行：模块提示对端要求重连，原样透传 UI。

### 3.2 指令全表

| 指令 | 应答 | 用途/时机 | 代码位置 |
|---|---|---|---|
| `AT+RX=2` / `AT+RX=1` / `AT+TX=1` | （无显式应答） | 音频路由预置：本机 / 接收 A2DP / 发送 A2DP，切模式前发 | `bluetooth_audio.cc::ApplyMode`、`bluetooth_control.cc::ApplyMode` |
| `AT+MODE=1/2/3/5` | `SET MODE n` | 模式切换，ack 超时 **1000ms**，重试 **3 次** | 同上 |
| `AT+GVER=1` | `AT+GVER=V<版本>` | 读固件版本；校验字符集 `[A-Za-z0-9.-_+]`、须以 `V` 开头 | `bluetooth_audio.cc:337` |
| `AT+GLBN=1` | `AT+LOCAL_NAME=<名>` | 查询蓝牙名（≤63 字节可打印 ASCII） | `bluetooth_control.cc:248` |
| `AT+SLBN=<名>` | 回显/后续 GLBN 为准 | **改名会重启模块 ≈700ms**，改名后必须重发当前模式（原厂 rename 流程：SLBN → 700ms → ApplyMode → GLBN） | `Bluetooth_rename` |
| `AT+INQUIRING` | `INQUIRING START` → 多行设备 → `INQ COMPLETE` | 扫描（**仅模式 2 允许**）；设备行格式 `AT+BT:<12位hex地址><名称>`，去重后上限 64 台 | `BluetoothScanDevices` |
| `AT+CONNECT=<12hex>` | `CONNECTING` → `CONNECT SUCCESS` / `CONNECT TIMEOUT` | 连接耳机/音箱/HID 对端；地址 12 位十六进制（`kAddrHexLen=12`） | `BluetoothConnectDevice` |
| `AT+PP=1` + `AT+BTSCO=1` | `SETUP SCO`（应答"通话模式 (SCO 已建立)"） | 模式 3 已连接后切**通话**（HFP/SCO）：先发 `AT+PP=1`，等 200ms，再 `AT+BTSCO=1` | `BluetoothSetCallMode(true)` |
| `AT+BTSCO=0` + `AT+PP=1` | `DISC SCO`（应答"音乐模式 (SCO 已断开)"） | 切回**音乐**（A2DP）：先发 `AT+BTSCO=0`，等 200ms，再 `AT+PP=1` | `BluetoothSetCallMode(false)` |
| `AT+SHORTCUT=<keys>`（`\r`结尾） | `AT+SHORTCUT=OK` / `=ERR` / `=DISCONNECTED` | 模式 5 下向电脑发 HID 键；键名串 ≤32 字符 | `Bluetooth_send_hid_shortcut` |
| `AT+WDATA=<槽>,<记录>` | `AT+WDATA=OK` | 写芯片内部存储（**面板 VCOM 校准记录，槽号 470**） | `panel_calibration_storage.cc:95` |
| `AT+RDATA=<槽>` | `AT+RDATA=<槽>,<记录>` | 读校准记录 | 同上:111 |
| `AT+FLUSHDATA=1` | `AT+FLUSHDATA=OK`（超时 3000ms） | 落盘刷写 | 同上:103 |

HID 键名实测集合（UI 测试页按钮，`bluetooth_screen.cc:660`）：`A B 1 ENTER SPACE TAB ESC BACKSPACE DELETE UP DOWN LEFT RIGHT CTRL+A CTRL+C CTRL+V ALT+TAB WIN+D`，组合按住 `ALT,UP` / `ALT,DOWN`，全部释放 `RELEASE`（后两类豁免"忙"互斥，保证按键必能松开）。

校准数据隔离：`AT+WDATA=/AT+RDATA=/AT+FLUSHDATA=` 行在 `HandleLineLocked` 首段被**过滤，不进 UI 日志**（注释"校准记录不进入页面日志"）。这确认了**BH1098G 自带非易失存储**，官方把墨水屏 VCOM 校准值存进蓝牙芯片——mogo 若迁移该校准需实现同套 WDATA/RDATA 事务。

### 3.3 启动时序（`bluetooth_audio.cc`）

```
上电 → SetPa(false) → uart.begin(39,38,115200,UART1) → 注册 rx 回调
     → ModeWorker 任务（可选 boot 时电源复位 power_hw_bt_power_reset）
     → 等待电源恢复后 kBootSettleUs = 700ms 稳定期
     → ApplyMode: "AT+RX=2" → 700ms → "AT+MODE=1"
       ack 1000ms 超时，失败重试 3 次（每次间隔 1s，且期间断电则整轮作废重来）
```

---

## 4. 电源与复位时序（P14 共享轨）

来源：`main/boards/common/display/epdiy/panel/epd_board_adapter.c:266`（`epd_board_adapter_bt_power_reset`）、`main/boards/common/power/topology/eink4_plus_power_hw.cc:227`（`power_hw_bt_power_reset`）、`config.h` 常量。

P14（TCA9555 Port1 bit4，编号 12）= **"4G+蓝牙+功放共享电源，高有效"**——断电复位是整体断电，4G 会一起掉。

```
epd_board_adapter_bt_power_reset():
  锁 output；拒绝重入/扩展器不可用 → ESP_ERR_INVALID_STATE
  P04(PA)=0, P03(MOTOR)=0
  P14 = 0                      ← 共享轨断电
  P03(MOTOR) = 1               ← 马达置高兼作放电泄流
  保持 POWER_DISCHARGE_MOTOR_PULSE_MS = 3000 ms
  P03 = 0；再等 POWER_BT_RESET_LOW_MS = 3000 ms（P14 低电平总时长下限）
  P14 = 1                      ← 恢复供电
  日志: "BT reset: P14 low, motor pulse %u ms, power wait %lu ms"
```

`power_hw_bt_power_reset()` 外层包络（顺序不可乱）：
```
SimpleUart.commandMutex() 上锁（排空在途 AT 事务）
→ power_hw_network_prepare_off()（4G 清理）
→ FlashCacheGuard（禁 flash 写）；马达 off、BluetoothAudio_SetPa(false)、BluetoothAudio_OnPowerOff()（epoch++，模式初始化作废）
→ epd_board_adapter_bt_power_reset()（上面时序）
→ 成功后等 POWER_RAIL_SETTLE_MS = 80 ms 才允许下一次刷屏
→ BluetoothAudio_OnPowerRestored()（触发重新 ApplyMode）；power_hw_network_restored(true)（4G 恢复）
```

`BluetoothResetModule(ready)` 用户级复位（设置页"点击复位蓝牙芯片"）：持 `PowerNeed::PeripheralReset` → 等调用方安全窗口 `ready()` → 调 `power_hw_bt_power_reset()` → 等 500ms → `ApplyMode(当前模式)` → 若模式 2 且有历史地址：再等 500ms → `AT+CONNECT=<上次地址>` 自动重连。

### 4.1 电源需求策略（音频功放）

- 模式 3（蓝牙接收）进入时置 `PowerNeed::BtAudio`，**跨页面保持**（页面退出也不放，`Bluetooth_release_page_audio_power()` 仅归还非模式 3 的临时需求）——A2DP 码流期间共享轨绝不能断。
- 通话切换会临时拉起功放：`SetAudioPowerLocked(mode3_audio || (call && 页面活跃))`。
- 上电稳定参数汇总：`POWER_RAIL_SETTLE_MS=80`、`kBootSettleUs=700000`、`POWER_DISCHARGE_MOTOR_PULSE_MS=3000`、`POWER_BT_RESET_LOW_MS=3000`。

---

## 5. 相关按键与外设（音频交互面）

| 项 | 位置 | 证据 |
|---|---|---|
| 音量+ / 音量- | TCA9555 **P10 / P11**（`EPD_IO_VOL_UP=8 / VOL_DOWN=9`） | 原厂 config.h 与 mogo `board_metalio_e4p.c`（`IO_VOL_UP=8, IO_VOL_DOWN=9`）逐字一致 |
| PA 使能 | P04 NS4150 CTRL 高有效 | config.h 注释 |
| 震动反馈 | P03 马达，`VIBRATION_MOTOR_PULSE_MS=50`，三档 `{35,50,70}ms` | config.h |
| 输出音量持久化 | NVS `audio/output_volume`，默认 80 | `bt_audio_codec.cc` |

---

## 6. 对 mogo Phase 4 的直接结论

1. **引脚全部落定，无需原理图**：I2S GPIO42/43/44/45（S31 从模式，无 MCLK），UART1 GPIO39(TX)/38(RX) @115200 8N1。mogo 板级 `board_metalio_e4p.c` 现缺这几组定义，按本文 §1/§2 补齐即可。
2. **协议以本文为准**：`AT+MODE/RX/TX/GVER/GLBN/SLBN/INQUIRING/CONNECT/PP/BTSCO/SHORTCUT/WDATA/RDATA/FLUSHDATA` 为 BH1098G 全集；`AT+EC*` 系列是 4G NT26 的，与音频无关。
3. **mogo 侧移植路径已验证**：`78__uart-uhci`（UHCI+GDMA，mogo 已用于总线探测）可替代原厂 busy-wait `SimpleUart`；I2S 侧直接照抄 §1.1 的 `i2s_std` 从机配置。
4. **红线**：P14 断电=4G+BT+功放全断，任何"复位蓝牙"必须走 §4 完整时序并先排空 UART 事务；模式 3 期间共享轨不可断；I2S 从机在 P14 低时**必然无时钟**，读写要挂在电源门控后。
5. **增益点**：BH1098G 自带非易失存储（校准槽 470 用法现成）；采集自带回声参考声道，做 AEC/通话免加硬件。

## 7. 剩余未决（不阻塞开工）

- HID 外设 report descriptor 精确布局（原厂 UI 仅暴露键名串；如需自定义键需抓描述符）。
- Opus 帧长/上行采样率的官方实际值（config 为 16k；60ms 惯例需抓包证实）。
- `AT+PP=1` 的确切语义（"prepare/pair"），原厂仅作通话切换伴随命令使用，照抄时序即可。
