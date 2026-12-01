# 伴侣 App 开发规划与规格（iOS / Android） / Companion App Specification

本文档是 **Phase 4：跨平台伴侣 App（iOS + Android APK）** 的完整开发规划、iOS 风格 UI/UX 交互规范、客户端模块架构、功能需求清单与双端联调契约。

This document specifies the Phase 4 cross-platform companion app (iOS & Android APK), covering milestones, Apple HIG UI/UX interactions, Flutter module architecture, functional requirements, and verified firmware/cloud wire contracts.

> [!NOTE]
> 上游前置阶段（Phase 1 固件本地三通道与统一应用引擎、Phase 2 轻量 Go 后端 `mogo-cloud`、Phase 3 固件 `cloud_sync_service` 与「设置 → 连接与时间 → 伴侣与云同步」登录门控）已在仓库实装。本文档中涉及固件与后端的所有接口字段均直接对应现有代码实现。

---

## 1. 目标、技术选型与上游基线 / Goals, Stack & Baselines

### 1.1 工程定位与技术栈

| 维度 | 选型与约定 | 说明 |
| --- | --- | --- |
| **工程路径** | 独立客户端仓库（推荐同级目录 `../mogo-companion`） | 与固件（`mogo-e4p`）及控制面后端（`backend/`）解耦，共享协议版本与测试向量 |
| **UI 框架** | **Flutter（3.x+, Dart 3）** | 单代码库双端产出（iOS `.ipa` + Android `.apk`）；以 Cupertino 组件库为主还原 iOS 18 极简质感 |
| **状态管理与路由** | `flutter_riverpod` + `go_router` | `go_router` 全局重定向实现强制登录门控；`AsyncNotifier` 隔离四通道传输状态 |
| **安全存储** | `flutter_secure_storage`（iOS Keychain / Android Keystore） | 仅存用户 `refresh_token`、`access_token`（内存为主）、设备 `ble_secret` 与单调 `ble_nonce` |
| **原生桥接能力** | BLE（`flutter_blue_plus`）、mDNS（`bonsoir`）、SoftAP（原生 MethodChannel：`NEHotspotConfigurationManager` / `WifiNetworkSpecifier`）、USB OTG（Android SAF / iOS Files） | 各通道实现统一 `SyncTransport` 抽象接口 |

### 1.2 上游已完成能力对齐表（Phases 1–3）

| 端侧 | 实装模块与文件 | 已提供能力 / 端口 |
| --- | --- | --- |
| **固件应用引擎** | `main/services/sync_apply_engine.h/.c` | 统一信封 JSON 解析、SHA-256 校验、原子落盘（待机/关机壁纸、透明书封、阅读背景、OTA 检验入库）与 USB-C `.readpico/sync/inbox.json` 消费 |
| **固件局域网/热点** | `components/wifi_transfer/wifi_transfer.c`<br>`components/wifi_transfer/wifi_transfer_mdns.c`<br>`main/apps/app_transfer.c` | `_mogo-sync._tcp.local`（端口 `80`，TXT `id`/`ver`/`screen=684x1216`）、`GET /api/sync/info`、`POST /api/sync/push`（`X-Mogo-Sync-Envelope` + Raw Body） |
| **固件 BLE 唤醒帧** | `main/services/ble_wake_protocol.h/.c` | GATT Service `0xFF10`、只读信息 Char `0xFF11`、签名指令 Char `0xFF12` 帧格式与常时间 HMAC-SHA256 编解码（待在 Phase 4 联调时挂载低功耗广播服务并与 `ble_page_turner` 协调射频互斥） |
| **固件云同步与设置页** | `main/services/cloud_sync_service.h/.c`<br>`main/apps/settings_cloud_sync.h/.c`<br>`main/apps/app_device_settings.c` | 独立 NVS `"mogo_cloud"`；未绑定门控 UI、6 位绑定码申请与轮询、`立即刷新同步`、`自动同步频率`（`关闭 / 亮屏联网时 / 每30分钟 / 每2小时 / 每6小时`）、`蓝牙唤醒直连` 开关、`云服务器地址` ASCII 键盘编辑、3 个 0 流量直连快捷入口 |
| **后端控制面** | `backend/`（Go + SQLite/Postgres + Cloudflare R2） | 注册/验证码/登录/Refresh 轮换、用户资料/改密/注销、Admin 用户管理与配额/OTA 发布、6 位码绑定、R2 预签名直传与 7 天清理、`sync/poll` + `sync/ack` |

---

## 2. 功能需求清单 / Functional Requirements

### 2.1 需求矩阵总览

| 编号 | 模块 | 优先级 | 核心需求描述 | 关键验收条件 |
| --- | --- | --- | --- | --- |
| **FR-01** | 认证与门控 | P0 | 支持邮箱/手机号注册（6 位验证码 + 60s 冷却）、账号密码登录、忘记密码重置；未登录时锁死所有业务 Tab，强制跳转欢迎/登录页 | `access_token` 过期自动无感刷新；Refresh Token 触发防重放报错 `token_reused` 时立即清会话退回登录页 |
| **FR-02** | 设备绑定与管理 | P0 | 输入墨水屏显示的 6 位绑定码调用 `POST /api/v1/device/pair/confirm` 完成绑定；绑定后拉取设备列表与 `ble_secret`；支持设备改名与解绑 | 多设备上限受服务端 `max_devices` 约束；解绑后同步清除本地 `ble_secret` |
| **FR-03** | 四通道智能调度 | P0 | 自动按 **「BLE 唤醒 → A 局域网 mDNS → B SoftAP 热点 → D USB-C OTG → 云端 R2」** 选路；支持手动强制选通道 | 同局域网或热点成功推送时，VPS 服务端流量消耗为 **0 B** |
| **FR-04** | 装饰工坊 | P0 | 支持 **壁纸（待机/关机）**、**锁屏透明书封**、**阅读背景** 裁剪至 `684×1216`，内置 16 级灰阶模拟、透明去底与叠字柔化 | 推送文件自动压缩至 `≤ 2 MiB`（目标 `60–200 KB`）；关机壁纸支持开关底部提示；应用后墨水屏即刻/下次刷新生效 |
| **FR-05** | 固件升级中心 | P0 | 查询 `/api/v1/ota/latest` 对比当前已绑定设备版本；优先用手机下载 `.bin` 校验 SHA-256 后经本地直连推入非活动 OTA 槽；离线时发送轻量化云端 OTA 通知任务 | 严禁自动静默重启墨水屏，设备收到 OTA 包仅入库等待用户手点重启 |
| **FR-06** | 个人与偏好 | P1 | 查看/编辑个人昵称与头像、修改密码、查看云端 `50 MB` 临时配额用量、设置仅本地直连开关、撤销待拉取云任务、注销账号 | 注销前需二次确认，成功后级联清理会话与设备绑定并退出到登录页 |
| **FR-07** | Admin 管理台 | P2 | 当 `/api/v1/users/me` 返回 `role == "admin"` 时，在「我的」中显示「管理后台」入口，支持用户检索、封禁/配额调整与 OTA 版本发布 | 普通 `user` 角色完全不可见，非管理员调用接口服务端返回 `403` |
| **FR-08** | 离线容错与 USB-C | P1 | Android 通过 SAF 授权选定挂载后的 `mogo` TF 卡写入文件与 `.readpico/sync/inbox.json`；iOS 生成打包目录并提供「文件 App」导出指引 | 多任务写入 `inbox.json` 严格不超过 `16` 条、`16 KiB`，含完整小写 64 位 SHA-256 |

---

## 3. UI 视觉与交互设计规范（iOS 风格） / UI & UX Specification

### 3.1 视觉系统（Apple HIG / iOS 18 极简风）

| 设计元素 | 浅色模式（Light） | 深色模式（Dark） | 规范说明 |
| --- | --- | --- | --- |
| **系统分组底色** | `#F2F2F7` | `#000000` | 页面根容器底色 |
| **分组卡片底色** | `#FFFFFF` | `#1C1C1E` | 圆角 `16pt`，无重投影，仅 `0.5pt` 描边 `#E5E5EA` / `#38383A` |
| **主操作按钮** | 底 `#1C1C1E` 字 `#FFFFFF` | 底 `#FFFFFF` 字 `#1C1C1E` | 胶囊圆角 `999pt`，呼应墨水屏黑白质感，高 `50pt` |
| **次强调与链接色** | `#007AFF` | `#0A84FF` | 文字按钮、分段选中指示 |
| **零流量直连徽章** | `#34C759` | `#30D158` | 状态文案：`局域网直连 · 0流量` / `热点直连 · 0流量` / `USB 离线` |
| **云端同步徽章** | `#007AFF` | `#0A84FF` | 状态文案：`云端同步中` / `待设备拉取` |
| **排版与触感** | SF Pro / PingFang SC | SF Pro / PingFang SC | 顶部采用 iOS Large Title（上滑平滑折叠为居中毛玻璃顶栏）；重要动作触发 `HapticFeedback.lightImpact()` |

### 3.2 全局导航与页面信息架构

```mermaid
flowchart TB
    Root{"鉴权门控 AuthGate\n(check refresh_token)"}
    Root -- "未登录" --> AuthStack["欢迎页 → 登录 / 注册(60s验证码) / 找回密码"]
    AuthStack -- "登录成功" --> CheckDev{"名下是否有设备?"}
    CheckDev -- "0 台设备" --> BindGuide["首绑引导 Sheet\n(输入墨水屏 6 位码)"]
    BindGuide --> MainTabs
    Root -- "已登录" --> MainTabs["四标签毛玻璃主框架 (MainTabScaffold)"]
    CheckDev -- ">= 1 台设备" --> MainTabs

    subgraph MainTabs["主 Tab 页面"]
        T1["Tab 1：设备\nDeviceDashboardPage"]
        T2["Tab 2：装饰\nStudioPage"]
        T3["Tab 3：升级\nOtaCenterPage"]
        T4["Tab 4：我的\nProfilePage"]
    end

    T1 --> S1["BLE 发现弹窗 / 6位码绑定 Sheet"]
    T1 --> S2["Wi-Fi BLE 配网 Sheet"]
    T1 --> S3["任务详情 / 历史队列页"]
    T2 --> S4["684x1216 裁剪与 16 灰阶调色面板"]
    T3 --> S5["更新日志 & 本地快推/云推确认 Sheet"]
    T4 --> S6["个人资料 / 改密 / 设备列表 / 管理员台(admin)"]
```

### 3.3 逐页 UI 原型与交互详设

#### 3.3.1 登录与注册门控页（未登录专属流）
1. **欢迎与登录页**：
   - 顶部留白 `48pt`，居中展示 `mogo` 标志 + 4.7 寸墨水屏线框插画（极简黑白线条）。
   - 圆角浅灰表单组（高 `50pt/行`）：`邮箱 / 手机号` 输入框、`密码` 密文框（右侧小眼睛切换）。
   - 黑色胶囊主按钮「登录」；下方文字链分列左右：「注册新账号」、「忘记密码」。
   - **合规提示**：登录/注册按钮下方提供可勾选小圆框「我已阅读并同意《用户协议》与《隐私政策》」，未勾选时轻抖提示。
2. **注册与找回密码页**：
   - 输入 `target` 后右侧显示「获取验证码」（触发 `POST /api/v1/auth/send-code`，按钮进入 `59s` 禁用倒计时）。
   - 密码输入实时校验 `8–128` 字符；注册成功后自动写入 `refresh_token`，若设备列表为空则自动上拉半屏「绑定我的墨水屏」Sheet。

#### 3.3.2 Tab 1：设备仪表盘（`设备`）
- **多设备切换器**：导航栏右侧显示当前设备名胶囊（点击下弹 iOS ActionSheet 切换名下其它 `mogo` 或进入「添加新设备」）。
- **主设备状态卡片（高 `176pt`）**：
  - 左侧：4.7 寸墨水屏微缩轮廓图（`9:16` 比例，内嵌最近一次成功推送的待机/书封缩略图）。
  - 右侧：设备名称（如 `Bing 的 mogo`）、系统版本胶囊 `v1.2.4`、TF 卡可用空间 `18.2 GB 可用`（在线时从 `/api/sync/info` 实时刷新）、顶部通道状态胶囊（绿色 `局域网直连 · 0流量` / 灰色 `设备离线 · 将走云端队列`）。
  - 底部三等分圆角快捷操作按钮（每枚高 `44pt`）：
    1. **`唤醒直连`**：向 BLE `0xFF12` 发送 `CMD_WAKE_LAN`（若未配网可提示切 `CMD_WAKE_AP` 热点），设备切入 mDNS 传输态后自动连接；若附近无 BLE 广播则提示「请确认墨水屏已开启『蓝牙唤醒直连』或靠近设备」。
    2. **`立即同步`**：在当前激活通道下冲刷待传草稿/重试失败队列；若在线提示最新设备状态。
    3. **`USB 同步`**：打开系统目录选择器（Android SAF / iOS Files 引导）生成标准 `inbox.json` 离线包。
- **添加与绑定设备 Sheet（Half-Sheet，圆角 `24pt`）**：
  - 顶部若扫描到支持唤醒服务的 BLE 广播设备，展示类似 AirPods 的「发现附近的墨水屏」快速卡片；下方提供 **6 位大字方格验证码输入框**（呼应墨水屏大字显示）及可选「为设备命名」字段。
  - 点击「确认绑定」调用 `POST /api/v1/device/pair/confirm` 并自动拉取 `ble_secret` 存入安全存储。
  - 绑定成功后展示可跳过的第 2 步「写入家庭 Wi-Fi 凭据（可选）」：校验 **2.4 GHz** 提示（明确告知 ESP32-S31 不支持 5 GHz Wi-Fi），通过 `CMD_PROVISION_WIFI` 写入 SSID/密码。
- **同步队列卡片（Inset Grouped List）**：
  - 分组 1「待设备拉取（云端队列）」：列出 `status == "pending"` 的任务（显示类型图标、缩略图、体积 `~96 KB`、创建时间），支持 **iOS 左滑撤回**（调用 `DELETE /api/v1/sync/tasks/{id}` 并立即释放配额）。
  - 分组 2「最近传输记录」：本地持久化最近 30 条流水，标注通道标签（`局域网` / `热点` / `USB` / `云端`）与耗时。

#### 3.3.3 Tab 2：装饰工坊（`装饰`）
顶部紧贴 NavigationBar 下方放置 iOS 原生 **Segmented Control**：`壁纸` | `锁屏书封` | `阅读背景`。

- **公共核心区：墨水屏模拟器画布（占屏高 52%，严格 `684:1216` = `9:16`）**：
  - 外框模拟 E4P 窄边框黑框 + 屏幕浅暖灰底色。
  - 手势交互：单指拖拽平移、双指捏合缩放；边界吸附与 Reset 复位双击。
  - 左上角胶囊开关：**`原图` / `16 级灰阶模拟`**（在独立 Isolate 实时运行与固件同源的 16 灰阶量化与 Bayer 有序抖动，无卡顿）。
  - 右下角胶囊开关：**`裁剪填满` / `完整显示`**（对应 `params.fit_mode = "crop_fill" | "contain"`）。
- **三种业务模式专属控件区**：
  1. **壁纸模式**：顶部胶囊切换 **`待机壁纸`**（`standby_wallpaper`） / **`关机壁纸`**（`shutdown_wallpaper`）；滑杆调节「亮度」「对比度」「抖动锐化」；选择关机壁纸时显示 iOS Switch **`显示底部关机提示文字`**（`show_shutdown_hint`）。
  2. **锁屏书封模式（`lock_cover`）**：支持导入透明 PNG 或普通图片；提供 **「一键去纯色背景」Switch + 容差滑杆（0–60）**（开启后实时显示棋盘格透明区并导出透明 PNG）；画布右上角提供 **「叠字模拟预览」开关**，开启后在图底叠加示例阅读正文，直观检查透明区域透出正文的效果。
  3. **阅读背景模式（`reader_bg`）**：选中图片后默认在画布上方叠加两段标准中文字号正文；下方提供 **「防遮字柔化遮罩」滑杆（50%–95% 白雾透明度）**，将柔化层烘焙进导出图片，保证墨水屏阅读清晰度。
- **底部双按钮操作栏**：
  - 次按钮「存草稿」（保存至手机本地相册/工坊缓存）；
  - 主按钮 **`推送并应用到墨水屏`**：
    - 检测到本地直连可达（A/B）：显示绿色标签「局域网/热点直连秒传（0 云流量）」，直接发送。
    - 本地不可达：弹出 iOS ActionSheet / Alert：**「设备当前不在身边，将压缩为约 XX KB 推送至云端队列，设备下次同步时自动生效（不消耗本地外网中转流以外的服务器流量）。」** 确认后执行预签名 PUT 与创建任务。

#### 3.3.4 Tab 3：系统升级中心（`升级`）
- **版本状态大卡片**：居中显示 `mogo OS` 徽标，横向对比 `当前版本 vX.Y.Z` → `云端最新 vA.B.C`（来源 `GET /api/v1/ota/latest`），显示固件包体积（如 `4.4 MB`）与 SHA-256 摘要前 8 位。
- **结构化中文更新日志卡片**：分点展示新增特性与修复项，若已是最新版本则显示绿色打勾「当前固件已是最新版本」。
- **零服务器流量升级双路径按钮**：
  - **`下载并极速推入墨水屏`**（优先模式）：
    1. 手机直接从 `download_url`（R2/CDN 直链）拉取 `.bin` 至沙盒缓存并校验 SHA-256；
    2. 优先走局域网 / 热点 `POST /api/sync/push`（`kind: "ota_firmware"`, `apply_immediately: false`）推送到墨水屏非活动 OTA 分区，或通过 USB-C 写入 `/update/mogo-update.bin` + `inbox.json`；
    3. 进度条实时展示发送百分比；完成后提示「固件已准备就绪，请在墨水屏弹出提示或『设置 → 系统升级』中确认重启」。
  - **`发送云端升级提醒`**（设备不在身边时可选）：向云端提交 `ota_firmware` 元数据任务（仅几百字节 JSON，`object_key` 复用 R2 发布地址），设备下次上线拉取后自行提醒下载。

#### 3.3.5 Tab 4：我的（`我的`）
- **账号资料卡**：头像、昵称、脱敏账号、角色徽章；点击进入「编辑个人资料 / 修改登录密码」。
- **我的设备管理**：绑定设备清单、点击修改设备名称（`PATCH /api/v1/devices/{id}`）、左滑或详情内二次确认解绑（`DELETE /api/v1/devices/{id}`）。
- **传输策略与云配额卡**：
  - `通道策略`：`智能直连优先（推荐）` / `仅本地直连（禁止上传云端）`
  - `移动网络推送云任务` Switch（关闭时仅在手机 Wi-Fi 下允许提交 R2 上传）
  - `云端待收临时空间` 进度条（例如 `1.2 MB / 50.0 MB`，数据源 `users/me.used_bytes` / `quota_bytes`）。
- **管理员控制台**（仅 `role == "admin"` 渲染）：用户搜索与状态列表、调整单用户配额/最大设备数、启用/停用账号、发布新版 OTA 元数据。
- **账号安全底栏**：`退出登录`（调用 `auth/logout` 清令牌）与危险操作 `永久注销账号`（弹窗强制输入确认文本并级联删除）。

---

## 4. Flutter 客户端模块与目录规划 / Client Architecture

```text
mogo-companion/
├── lib/
│   ├── app/
│   │   ├── app.dart                    # Material/Cupertino 主题注入与根配置
│   │   ├── router.dart                 # go_router + AuthState 登录门控重定向
│   │   └── theme.dart                  # iOS 18 色彩/圆角/字体 Design Tokens
│   ├── core/
│   │   ├── config/server_config.dart   # 默认与自定义云后端 HTTPS 基地址
│   │   ├── network/api_client.dart     # Dio 实例 + JWT 注入 + 单飞并发 Refresh 锁
│   │   ├── storage/secure_vault.dart   # token、ble_secret、单调 ble_nonce 持久化
│   │   ├── crypto/hash_util.dart       # 流式 SHA-256 与 BLE HMAC-SHA256 签名
│   │   └── models/sync_envelope.dart   # 与固件 100% 一致的统一同步信封模型
│   ├── transport/
│   │   ├── sync_transport.dart         # 统一传输抽象接口 + 通道枚举
│   │   ├── transport_router.dart       # 智能调度器（BLE 唤醒 → A → B → D → Cloud）
│   │   ├── lan_mdns_transport.dart     # _mogo-sync._tcp 发现 + /api/sync/info & push
│   │   ├── softap_transport.dart       # 原生通道一键连接 mogo-XXXX (192.168.4.1)
│   │   ├── ble_wake_transport.dart     # GATT 0xFF10 扫描、读 0xFF11、写签名 0xFF12
│   │   ├── usb_otg_transport.dart      # Android SAF 写目录 + 生成 inbox.json / iOS 导出
│   │   └── cloud_r2_transport.dart     # presign → PUT R2 → POST sync/tasks
│   ├── imaging/
│   │   ├── eink_processor.dart         # Isolate 管线：缩放裁剪 684x1216 + 大小控制
│   │   ├── eink_dither.dart            # 16 级灰阶曲线 + Bayer 4x4 有序抖动预览算法
│   │   ├── cutout_matte.dart           # 透明书封纯色背景抠除（Flood/Color-key）
│   │   └── reader_bg_blender.dart      # 阅读背景白雾柔化混合层
│   └── features/
│       ├── auth/                       # 登录、验证码注册、找回密码页面与状态
│       ├── device/                     # Tab 1 仪表盘、6 位码绑定、BLE 配网与任务列表
│       ├── studio/                     # Tab 2 装饰工坊画布、参数滑杆与预览渲染
│       ├── ota/                        # Tab 3 升级检查、手机代下、本地/云端下发
│       ├── profile/                    # Tab 4 个人中心、设备编辑、配额、注销
│       └── admin/                      # Admin 管理台（条件路由挂载）
├── ios/Runner/                         # NEHotspotConfiguration、NSLocalNetworkUsageDescription、BLE 权限
└── android/app/src/main/               # WifiNetworkSpecifier、SAF Intent、NEARBY_WIFI/BLE 权限
```

### 4.1 关键模块行为约束

1. **JWT 单飞续期锁（`ApiClient`）**：并发请求遇 `401` 时，仅允许一条协程调用 `POST /api/v1/auth/refresh`，其余请求挂起等待新 `access_token`；由于后端实施 Refresh Token 防重放（一旦重复提交旧刷新令牌会吊销整条会话），客户端禁止并发重复调用刷新接口。
2. **BLE Nonce 单调存储（`SecureVault`）**：针对同一 `device_id` 持久化递增 `uint32 ble_nonce`；每次成功向 `0xFF12` 发送签名命令前先 `+1` 并落盘。
3. **图像产物边界（`eink_processor.dart`）**：
   - 导出分辨率严格对齐 `684 × 1216`（旋转竖屏适配，避免固件侧高内存重采样）；
   - `standby_wallpaper` / `shutdown_wallpaper` / `reader_bg` 默认导出灰度或轻量 JPG（Quality 82–90，保证单张 `≤ 2 MiB`，典型 `60–180 KB`）；
   - `lock_cover` 含透明通道时强制导出 PNG（扩展名 `.png`），确保与 `sync_apply_engine` 扩展名校验一致。

---

## 5. 双端与云端精确接口契约（已冻结协议） / Wire Contracts

### 5.1 统一同步信封（四通道通用 JSON）

`sync_envelope_t` 字段要求如下（对应 `main/services/sync_apply_engine.h`）：

| 字段 | 类型 | 约束 / 说明 |
| --- | --- | --- |
| `task_id` | string | 任务 ID，最长 39 字符 |
| `kind` | string | 枚举：`standby_wallpaper` \| `shutdown_wallpaper` \| `lock_cover` \| `reader_bg` \| `ota_firmware` |
| `filename` | string | 单段安全文件名（禁 `/ \ ..` 等字符，长度 `< 120`）；图片后缀 `.jpg/.jpeg/.png`，OTA 后缀 `.bin` |
| `size` | number | 正整数字节数；图片上限 `20 MiB`（云端 R2 预签单图限制 `≤ 2 MiB`），OTA 上限 `5 MiB` |
| `sha256` | string | 文件内容的小写 64 位十六进制 SHA-256 |
| `apply_immediately` | boolean | 默认 `true`；`ota_firmware` 必须传 `false`（由用户手动在设备上确认重启） |
| `params.fit_mode` | string | `"crop_fill"`（壁纸默认） \| `"contain"`（透明书封默认） |
| `params.show_shutdown_hint` | boolean | 仅 `shutdown_wallpaper` 生效，控制底部提示文字显示 |
| `params.target_version` | string | `ota_firmware` 目标版本号（最长 32 字符） |

### 5.2 本地局域网 / SoftAP 直连 HTTP（端口 `80`）

- **mDNS 发现**：Service Type `_mogo-sync._tcp.local`，端口 `80`，TXT 记录含 `id`、`ver`、`screen=684x1216`。SoftAP 固定地址 `http://192.168.4.1`（SSID `mogo-XXXX`，默认口令 `mogo1234`）。
- **`GET /api/sync/info`**：返回设备名称、屏幕尺寸、协议版本、是否挂载 TF 卡及剩余空间：
  ```json
  { "name": "Bing 的 mogo", "screen": "684x1216", "proto": 1, "sd": true, "free_bytes": 19542179840 }
  ```
- **`POST /api/sync/push`**：
  - 请求头必填：**`X-Mogo-Sync-Envelope`**（单行 JSON 字符串，长度 `< 1024 B`，结构同 5.1）；
  - 请求体：**Raw Binary**（直接传输图片或固件原始字节流，勿包装 multipart）；
  - 返回 `200 OK`：`{"ok":true,"kind":"standby_wallpaper","applied":true,"ota_ready":false}`。

### 5.3 BLE 唤醒 GATT 帧协议（Service `0xFF10`）

- **可读特征 `0xFF11`**：紧凑 JSON（`≤ 128 B`），返回 `device_id`、`fw_version`、`battery_percent` 与状态位标志。
- **可写特征 `0xFF12`**（最大 `148 B`，网络字节序 Big-Endian）：
  - `[0..1]` Magic：`'M', 'W'` (`0x4D, 0x57`)
  - `[2]` Version：`0x01`
  - `[3]` Command：`1 = CMD_WAKE_LAN`（停 BLE 启 STA+mDNS）\| `2 = CMD_WAKE_AP`（停 BLE 启 SoftAP）\| `3 = CMD_PROVISION_WIFI`（写 2.4G Wi-Fi 并启 STA）
  - `[4..7]` Nonce：`uint32_t`（严格单调递增，防重放）
  - `[8]` `ssid_len`（仅 Command=3 非 0，`1..32`）
  - `[9]` `pass_len`（仅 Command=3 非 0，`0..64`，仅 ASCII 可打印字符）
  - `[10 .. 10+ssid_len+pass_len-1]` UTF-8 `ssid` + `password` 明文载荷
  - `[最后 32 字节]` `HMAC-SHA256(key = ble_secret_32bytes, msg = frame[0 .. body_len-1])`

### 5.4 USB-C OTG 离线清单（`.readpico/sync/inbox.json`）

- 客户端通过系统文件权限挂载 `mogo` TF 卡根目录后：
  1. 将待机壁纸/关机壁纸/透明书封/阅读背景或固件包拷贝至 TF 卡暂存目录或目标目录（例如 `/sdcard/.readpico/sync/staged/<filename>`，OTA 可直接放 `/sdcard/update/mogo-update.bin` 并由 `inbox.json` 引用或直接写入 `filename`）；
  2. 写入 `/sdcard/.readpico/sync/inbox.json`（最多 `16` 项，总长 `< 16 KiB`）：
     ```json
     {
       "version": 1,
       "items": [
         {
           "task_id": "usb_01",
           "kind": "standby_wallpaper",
           "filename": "wp_01.jpg",
           "staged_path": "/sdcard/.readpico/sync/staged/wp_01.jpg",
           "size": 98420,
           "sha256": "...",
           "apply_immediately": true,
           "params": { "fit_mode": "crop_fill" }
         }
       ]
     }
     ```
  3. 用户安全弹出并拔掉 USB-C 线后，墨水屏退出 U 盘模式重挂 TF 卡时由 `app_media` 自动扫描执行并在完成后移除 `inbox.json`。

### 5.5 远程云服务核心 HTTP 路由（对照 `backend/internal/api/server.go`）

| 业务分组 | 路由 | 客户端用途与核心参数 |
| --- | --- | --- |
| **认证** | `POST /api/v1/auth/send-code`<br>`POST /api/v1/auth/register`<br>`POST /api/v1/auth/login`<br>`POST /api/v1/auth/refresh`<br>`POST /api/v1/auth/logout`<br>`POST /api/v1/auth/reset-password` | `send-code`: `{target, purpose}` (`register` \| `reset_password`)；<br>`register`/`login`: 返回 `access_token`、`refresh_token`、`user`；<br>`refresh`: 单飞轮换 `{refresh_token}` |
| **用户** | `GET / PATCH / DELETE /api/v1/users/me`<br>`POST /api/v1/users/me/password` | 查改个人资料与配额（`used_bytes`/`quota_bytes`）、修改密码、注销账号 |
| **设备** | `POST /api/v1/device/pair/confirm`<br>`GET /api/v1/devices`<br>`PATCH / DELETE /api/v1/devices/{id}`<br>`GET /api/v1/devices/{id}/ble-secret` | `confirm`: `{code, device_name}`；<br>绑定成功后按 `id` 拉取 64 位 Hex `ble_secret` 并解码为 32 字节密钥存密钥库 |
| **云同步** | `POST /api/v1/sync/presign`<br>`POST /api/v1/sync/tasks`<br>`GET /api/v1/sync/tasks`<br>`DELETE /api/v1/sync/tasks/{id}` | 1. `presign`: `{device_id, kind, filename, size, sha256, content_type}` → 取 `object_key`、`upload_url`；<br>2. 客户端直接 `HTTP PUT upload_url` 上传至 R2（不经 VPS）；<br>3. `POST /api/v1/sync/tasks`: 提交控制面 JSON 入队 |
| **OTA** | `GET /api/v1/ota/latest` | 读取最新版本号、`sha256`、`size`、`changelog` 与 R2 直链 |
| **管理** | `GET /api/v1/admin/stats`<br>`GET /api/v1/admin/users`<br>`PATCH /api/v1/admin/users/{id}`<br>`POST /api/v1/admin/ota` | 仅 `role == "admin"` 账号可用 |

---

## 6. 分 Milestone 开发计划与测试验收 / Phased Milestones & Acceptance

| 里程碑 | 交付范围 | 关键完成标志（DoD） |
| --- | --- | --- |
| **M4.1 基础框架与登录门控** | Flutter 工程脚手架、iOS 18 Theme、`SecureVault`、Dio 单飞 Refresh 拦截器、`AuthGate`、登录/注册/找回密码页 | 对接本地 Docker `backend/` 跑通注册限频、登录、令牌轮换、注销与未登录路由强拦截 |
| **M4.2 绑定、BLE 与四通道路由** | 设备 Tab、6 位码绑定、BLE 扫描与 `0xFF12` HMAC 唤醒/配网帧构造、mDNS 发现、SoftAP 原生桥、USB SAF `inbox.json` 写入、R2 Presign 直传与队列左滑取消 | 四种通道全部能将标准测试图成功推入真机并被 `sync_apply_engine` 接收 |
| **M4.3 装饰工坊（图像处理引擎）** | `684×1216` 裁剪画布、16 灰阶+抖动实时渲染 Isolate、透明书封去底、阅读背景叠字与白雾遮罩、双通道/离线发送流 | 在真机屏上对比「App 灰阶预览」与「墨水屏实拍」，边缘清晰度与暗部层次接近 |
| **M4.4 升级中心与个人/Admin 页** | OTA 版本对比与更新日志展示、手机代下 `.bin` 本地秒传 OTA 分区、云端 OTA 提示任务创建、我的页面、Admin 管理台 | 实现通过手机本地局域网无 VPS 流量向墨水屏写入新版本固件并完成手动重启升级 |
| **M4.5 双端系统权限与上线验收** | iOS（Info.plist 局域网/BLE/Wi-Fi 配置能力 + Sign/Archive）与 Android（APK 构建、权限动态引导、不同品牌机型 SAF/WifiNetworkSpecifier 兼容） | 完整通过跨网络与 400 GB VPS 流量实测：本地通道 VPS 流量 `0 B`，1 万台估算月控制面流量 `< 2 GB` |

### 6.1 联调与验收核对单

1. **权限与门控核对**：
   - 未登录状态无法打开任何设备/装饰/升级页面；注销或被管理员停用账号（`403`）后能正确清理本地秘密并返回登录页。
2. **BLE 唤醒与射频协同检查**（需同步确认固件侧 BLE 唤醒服务挂载状态）：
   - 开启固件「设置 → 伴侣与云同步 → 蓝牙唤醒直连」后，App 发送 `CMD_WAKE_LAN` 应携带递增 Nonce 与合法 HMAC，设备停 BLE 起 Wi-Fi 并自动通过 `_mogo-sync._tcp.local` 被 App 发现。
3. **跨通道全业务验收**：
   - 局域网 mDNS / 热点 `mogo-XXXX` / USB-C `inbox.json` / 云端 R2 四条路径，分别测试 `standby_wallpaper`、`shutdown_wallpaper`（含提示文字开关）、`lock_cover`（含透明 PNG）、`reader_bg` 与 `ota_firmware`（校验后仅就绪不自动重启）。
4. **VPS 流量压测核对**：
   - 使用抓包或后端统计确认所有图片、OTA 二进制 PUT/GET 均直接命中 Cloudflare R2 域名，VPS 控制面仅承载 JSON 请求与响应。
