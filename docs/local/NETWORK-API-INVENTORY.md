# mogo 网络请求 API / 接口 / 功能梳理

> 生成时间：2026-11-30 · 基点：`36cf21a`（tag `v1.2.4`）
> 本文依据源码静态盘点（`main/services/`、`main/ota/`、`main/time/`、`components/wifi_transfer/`），不构成新的功能验收；2026-11-30 经用户要求入库。
> 相关契约：`docs/development/guides/NETWORK.md` · `WEATHER.md` · `PLATFORM_OTA.md` · `CLOUDZAO_TRANSFER.md` · `PERSISTENCE.md`

## 0. 总览

固件的网络分两个方向：

- **出站（客户端）**：OTA 升级、天气、主题背景、字体下载、CloudZao 收书、SNTP 校时。全部 HTTPS（除主题备用镜像为签名放行的固定 IP:端口 HTTP），TLS 用 `esp_crt_bundle` 校验。
- **入站（设备内置 HTTP 服务器）**：`components/wifi_transfer` 传书网页，热点 `mogo-XXXX`（口令 `mogo1234`）/已有 WiFi 下浏览器直连，网页资源全内嵌、不走外网。

承载层：`network_policy` 定义 `NETWORK_BEARER_WIFI / CELLULAR` 与 `WIFI / CELLULAR / AUTO(WiFi 优先|4G 优先)` 路由；`network_service` 统一联网租约与校时会话；`network_http` 为 4G HTTPS 提供有界 DNS 地址选择（每会话单任务独占）。

## 1. 出站 API（客户端请求）

### 1.1 OTA 升级（`main/ota/ota_online.c` + `ota_release.c`）

| 项 | 值 |
| --- | --- |
| 升级清单 | `GET {PICO_OTA_FEED_URL}?t=<unix时间戳>`，默认 `https://mogo.mantake.shop/api/v2/ota/devices/mogo-e4p/update.json`（Kconfig 可覆盖） |
| 固件下载源白名单 | `https://mogo.mantake.shop/files/firmware/ota/` · `https://wegooo-cell.github.io/read-pico-reader/` · `https://chopper1026.github.io/mogo-e4p/` · 可选 `CONFIG_PICO_OTA_EXTRA_ORIGIN` 自建前缀 |
| 功能 | 检查更新 → 严格解析公开清单（版本 ≤3 段数字 + `-rcN`）→ 从白名单前缀下载 update.bin → 校验升级 |
| 安全红线 | 正式构建只认 `https://`（`CONFIG_PICO_OTA_ALLOW_HTTP` 仅本地联调）；URL 必须命中白名单前缀、前缀后只允许单个 `.bin` 文件名，**不跟随任意重定向**（防替换下载源）；联网 OTA 仅读官方服务器清单，无 GitHub 回退源（README 品牌边界） |

### 1.2 天气（`main/services/weather_service.c`）

| 项 | 值 |
| --- | --- |
| Origin | `CONFIG_PICO_COMPONENT_API_ORIGIN`，默认 `https://mogo.mantake.shop`，URL 拼为 `{origin}/api/v2{path}` |
| 选城搜索 | `GET /api/v2/components/weather/locations?q=<城市>&page=<n>&pageSize=<批量>`（中文选城，分批在 RAM，无全量城市字典、无 key） |
| 预报 | `GET /api/v2/components/weather/forecast?locationId=<id>&maxAgeHours=<n>` |
| 功能 | 首页天气组件今日/明日、灰阶背景随天气；独占短连接 + 两日缓存（NVS，过期不显示虚构预报）；同一可信 HTTPS 响应可校准参照时间（旧响应不得回退时间/延长有效期） |

### 1.3 主题背景（`main/services/theme_bg_service.c`）

| 项 | 值 |
| --- | --- |
| 目录 | `GET /api/v2/components/theme-backgrounds`（官方 origin 同上） |
| 主题包 | 按包下载 684×200 灰度 PNG，SHA-256 逐包校验，缓存 TF `/sdcard/.readpico/theme-backgrounds/`（`catalog.bin` + 各包 `index.bin`，本地 "MTBC" v1） |
| 签名发布 | 签名路径切到 release 对象（64 位 hex 摘要文件名），发布用 P-256 (SEC1) 签名者公钥（`MOGO_THEME_SIGNER_HEX`）验签 |
| 备用镜像 | 官网不可达时切固定公网 IPv4 镜像 `http://<MOGO_THEME_MIRROR_IPV4>:<MOGO_THEME_MIRROR_PORT 默认8080>`，**仅接受签名 release 路径**（v1.2.4 新增，README"官网连接失败自动切换主题下载"） |
| 功能 | 首页/书架/文件/设置主题背景，按日轮换或固定（v1.2.3 起） |

### 1.4 系统字体下载（`main/services/font_download.c`）

| 项 | 值 |
| --- | --- |
| 目标 | 霞鹜新晰黑屏显版 `LXGWNeoXiHeiScreen.ttf`（约 7.67 MB），写 TF `/sdcard/fonts/` |
| 镜像（按序自动回退） | `https://mirrors.huaweicloud.com/repository/toolkit/CTAN/fonts/lxgw-fonts/…` · `https://mirrors.cloud.tencent.com/CTAN/fonts/lxgw-fonts/…` · `https://mirrors.pku.edu.cn/ctan/fonts/lxgw-fonts/…` · `https://mirrors.ustc.edu.cn/CTAN/fonts/lxgw-fonts/…` |
| 校验 | 10s 超时；4–24 MB 长度范围 + TrueType SFNT 结构校验（路径不带版本号以兼容上游小版本） |
| 功能 | 开机引导第 3 步 / 设置「下载推荐字体」；只写字体目录，不改用户文件与设置 |

### 1.5 CloudZao 收书（`main/services/cloudzao_service.c` / `cloudzao_wire.c` / `cloudzao_receive.c`）

| 项 | 值 |
| --- | --- |
| 主机 | `claw.cloudzao.cn`（`CZ_HOST`），`esp_tls` 直连 HTTPS；请求构造在 `cloudzao_wire`，伙伴接口在 `cloudzao_partner` |
| 接收下载 | 收件文件从 URL 下载，只接受 `https://`；唯一例外是 CloudZao 对部分 OSS 资源返回的 HTTP 签名 URL——仅当主机以 `.aliyuncs.com` 结尾才借用该目标，且**实际连接仍走 443/TLS**。写 TF `.readpico/cloudzao/incoming.part` 后落位 |
| 功能 | 手机 App（yun.cloudzao.com）发书 → 设备直连收件、发版接入配置、TF 交还；独占 HTTPS 与 TF 句柄，不动无线电开关/路由偏好；契约见 `guides/CLOUDZAO_TRANSFER.md`（Kconfig `MOGO_CLOUDZAO_TRANSFER` 开关） |

### 1.6 校时（`main/services/network_service.c` + `main/time/`）

| 项 | 值 |
| --- | --- |
| SNTP | `esp_netif_sntp` 多服务器：`203.107.6.88`（阿里云）、`162.159.200.123`（Cloudflare NTP）、`ntp.aliyun.com` |
| 网页对时 | 传书页 `POST /clock`（浏览器时间写入 RTC，见 §2） |
| 响应内校时 | 天气 HTTPS 预报自带时钟可参与校准（见 1.2） |
| 功能 | 后台 `rtc_sync` 任务 + 对时准入策略（`time_sync_policy`：下限、冷却、次数上限）；日历锁屏/手账日期依赖北京时间 |

### 1.7 诊断与支撑

- `main/diagnostics/network_diagnostics.[ch]`：按 owner/bearer 记录 HTTP 失败阶段、响应接收量、数据解析失败——**写本机 TF 诊断日志（system_log），不上传服务器**。
- `main/services/network_http.[ch]`：4G HTTPS 有界 DNS 地址选择（记住 preferred/failed 地址），会话由单个业务任务独占；被天气/主题/cellular(NT26) 共用。
- `main/services/cellular/`：NT26 4G 模块承载（`NETWORK_BEARER_CELLULAR` 来源）。
- `main/services/network_service.[ch]`：Wi-Fi 连接/扫描/8 组已保存网络、联网租约（业务互斥）、校时会话。

## 2. 入站接口（设备内置 HTTP 服务器，`components/wifi_transfer`）

热点模式：连 `mogo-XXXX`（默认口令 `mogo1234`）打开屏幕显示的地址；WiFi 模式：同网段直连。页面资源全部内嵌于固件。全部路由（app 层 `httpd`）：

| 路由 | 方法 | 功能 |
| --- | --- | --- |
| `/` | GET | 传书主页（文件工作台 / 壁纸裁剪 / 签名三栏，纯白底「墨水屏」） |
| `/info` | GET | 设备信息（型号、容量、版本） |
| `/upload` | PUT | 书籍上传（`books/`，文件名 ≤232 字节，同名替换需确认） |
| `/image-upload` | PUT | 图片上传（≤20 MiB，壁纸等） |
| `/font-upload` | PUT | 字体上传（≤32 MiB） |
| `/file-upload` | PUT | 任意文件上传（含空文件，TF 相对路径 ≤238 字节） |
| `/files` | GET / POST | 目录浏览列表 / 变更（新建文件夹、重命名、复制、删除确认） |
| `/books` | GET / POST / DELETE | 书架查询 / 归类移动 / 删除 |
| `/signature` | GET / POST | 设备签名读取 / 保存写入配置 |
| `/logs` | GET | 系统日志状态（只读） |
| `/logs/download` | GET | 下载已记录日志（配合「设置→电源管理→日志调试」） |
| `/clock` | POST | 浏览器时间对时（写 RTC） |
| `/titles` | GET / POST | 书名索引读取 / 更新 |
| `/wifi` | POST / DELETE | 配网：连接/保存（最多 8 组）/ 逐个遗忘 |

配套语义：上传逐文件发送、UTF-8 字节计名、队列保留最近 40 条历史、失败可重试；上传期间设备须停留在传输页（离开即停服务）；进度监视 `book_progress_watch` 使传书与阅读进度写入互斥。USB 模式为 TinyUSB MSC 直读 TF，不经 HTTP。

## 3. 功能 → 接口映射速查

| 用户功能 | 网络路径 |
| --- | --- |
| 检查更新 / 联网 OTA | §1.1 官方 feed + 白名单下载 |
| 首页天气组件、选城 | §1.2 两个 `/api/v2/components/weather/*` |
| 首页/四页主题背景 | §1.3 目录+包下载，签名镜像回退 |
| 开机引导「下载推荐字体」 | §1.4 四个国内 CTAN 镜像 |
| CloudZao App 发书收件 | §1.5 `claw.cloudzao.cn` + 收件下载 |
| 日历锁屏/手账日期正确 | §1.6 SNTP / 网页对时 / 响应时钟 |
| 手机/电脑浏览器传书、壁纸、签名、配网、日志下载、对时 | §2 全部 20 条内置路由 |
| 日常传书 + 离线阅读 | **不需要外网**（README 明确边界） |

## 4. 安全与边界要点

1. **官方域收口**：天气/OTA/主题共用 `mogo.mantake.shop`；OTA 额外保留两个 GitHub Pages 历史源 + menuconfig 自建前缀，全部前缀严格匹配、禁重定向。
2. **传输安全**：客户端一律 `esp_crt_bundle` TLS；主题镜像是唯一受控 HTTP 例外（固定 IPv4+端口，仅签名 release 路径 + P-256 验签兜底）。
3. **入站安全**：内置服务器仅监听局域网/热点，无鉴权（依赖热点口令）；上传有类型/大小/长度校验与同名确认；日志接口只读。
4. **数据边界**：诊断只写本机 TF；词库不提供联网安装；设置备份不导出主题 PNG。
