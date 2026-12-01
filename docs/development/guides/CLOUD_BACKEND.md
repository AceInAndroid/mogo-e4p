# 云同步轻量后端开发需求与架构规格（`mogo-cloud`） / Cloud Backend Specification

本文档是 `mogo-e4p` 墨水屏与跨平台伴侣 App 的 **轻量云同步后端（`backend/` / `mogo-cloud`）** 的完整需求文档、系统架构、数据库设计、REST API 契约、安全模型与部署运维规范，与 [伴侣 App 开发规格](COMPANION_APP.md) 配套使用。

This document defines the requirements, control/data-plane architecture, database schema, REST API contract, security model, and deployment rules for `mogo-cloud` (`backend/`), paired with the [Companion App Specification](COMPANION_APP.md).

---

## 1. 背景与 400 GB VPS 流量控制架构 / Architecture & Bandwidth Budget

### 1.1 核心设计目标
1. **强账号与登录门控**：用户必须先完成注册与登录、并将墨水屏绑定至名下账号，方可使用远程云同步与 OTA 队列服务。
2. **控制面与数据面彻底分离（400 GB VPS 可撑数万台设备）**：
   - **VPS 控制面（Go 单二进制 + PostgreSQL/SQLite）**：只处理认证、用户信息、后台管理、6 位配对码、预签名签发、同步任务清单与 ACK 的轻量化 JSON（单次交互 `< 1 KB`），**严禁中转图片或 OTA 二进制流**。
   - **对象存储数据面（Cloudflare R2，S3 兼容、零出站费）**：伴侣 App 先将图片压缩至墨水屏原生 `684×1216`（约 `60–200 KB`），凭后端签发的短期预签名 PUT URL 直传 R2；墨水屏轮询获取短期预签名 GET URL 后直连 R2 下载，应用成功后发送 ACK，后端立即异步删除 R2 临时对象并释放用户配额；Bucket 同时配置 7 天自动过期兜底。
   - **OTA 固件分发**：固件包 `.bin` 直接托管于 R2 自定义域名（如 `dl.inkflow.zhangbing.tech`），后端仅返回版本清单 JSON。

```mermaid
flowchart LR
    APP["伴侣 App\n(iOS / Android)"] -- "1. 登录/配额校验/申请预签名 JSON" --> VPS["mogo-cloud 控制面\n(400 GB VPS · 仅 JSON)"]
    APP -- "2. PUT 直传图片 (0 VPS 流量)" --> R2["Cloudflare R2\n(7天 TTL + ACK 即删)"]
    APP -- "3. 提交任务元数据 JSON" --> VPS
    EINK["mogo-e4p 固件\n(ESP32-S31)"] -- "4. GET /sync/poll 拉清单 JSON" --> VPS
    EINK -- "5. GET 直下图片/OTA (0 VPS 流量)" --> R2
    EINK -- "6. POST /sync/ack (204)" --> VPS
    VPS -- "7. 异步 S3 DELETE 删对象 & 返配额" --> R2
```

### 1.2 月流量测算模型（10,000 台活跃设备）
- 每台设备日均唤醒轮询 8 次（~500 B/次）+ 月均云推 10 张图控制面交互 ≈ `150 KB / 设备 / 月`。
- **10,000 台活跃设备月耗 VPS 总流量约 `1.5 GB`**，占 400 GB VPS 额度的 `< 0.4%`。
- 容器运行内存上限约束在 `128 MB`（Go 进程常驻内存 `< 50 MB`，Argon2id 限制为 32 MiB/次以适配小内存 VPS）。

---

## 2. 功能需求清单 / Functional Requirements

| 编号 | 模块 | 优先级 | 需求描述 | 验收标准 |
| --- | --- | --- | --- | --- |
| **BR-01** | 账号注册与验证码 | P0 | 支持邮箱/手机号注册与找回密码；发送 6 位数字验证码（10 分钟有效、60 秒防刷冷却、单日上限）；密码长度 `8–128` 位，使用 Argon2id 哈希存储 | 重复注册返回 `409 already_registered`；超频返回 `429 rate_limited`；首个注册用户或 `ADMIN_BOOTSTRAP_EMAIL` 自动具备 `admin` 角色 |
| **BR-02** | 登录与会话安全 | P0 | 登录签发 HS256 JWT Access Token（默认 2h）与 32 字节 Refresh Token（默认 30d，数据库仅存 SHA-256 哈希）；支持刷新轮换与登出吊销 | 若旧 Refresh Token 被重放，服务立即吊销该用户关联会话并返回 `401 token_reused`；被停用账号（`status != active`）拦截返回 `403` |
| **BR-03** | 用户信息与注销 | P0 | 已登录用户可查询资料与云配额用量、修改昵称与头像、校验原密码后改密、永久注销账号 | 注销账号时级联清理用户会话、解绑名下设备、清理未收任务并异步删除对应 R2 对象 |
| **BR-04** | 管理员用户与 OTA 管理 | P1 | 仅 `role == "admin"` 可访问系统统计概览、分页搜索用户列表、查看单用户详情、封禁/解封账号、调整 `quota_bytes` 与 `max_devices`、动态发布新版 OTA 清单 | 普通用户调用 `/api/v1/admin/*` 一律返回 `403 forbidden` |
| **BR-05** | 6 位码设备绑定与密钥 | P0 | 墨水屏匿名限频申请 6 位绑定码（10 分钟有效 + `device_secret`）→ App 登录态输入 6 位码确认归属 → 墨水屏轮询原子领取设备 `access_token`、`refresh_token`、`ble_secret`（64 Hex）与脱敏 `account_hint` | 状态机严格 `pending → confirmed → claimed` 原子迁移；设备令牌支持单次轮换刷新；App 可查看设备列表、改名、解绑及拉取 `ble_secret` |
| **BR-06** | R2 预签名与同步队列 | P0 | 校验用户登录、设备归属、文件类型/扩展名、大小上限（单图 `≤ 2 MiB`、OTA `≤ 5 MiB`）、64 位小写 SHA-256 及用户配额（默认 `50 MB`）后签发 AWS SigV4 PUT URL；入队时事务扣减 `used_bytes`；设备轮询下发短期 GET URL；ACK 返回 `204` 并释放配额与删除 R2 对象 | 超配额返回 `402 quota_exceeded`；对象键严格绑定 `sync/<user_id>/<device_id>/...` 防止越权引用他人对象 |
| **BR-07** | 后台清理与健壮性 | P1 | 10 分钟定时清理过期验证码、过期绑定码与超时未拉取的 `sync_tasks`，同步返还用户配额并删除残余 R2 对象；支持优雅停机与 `/healthz` 探活 | 清理任务不阻塞正常 HTTP 请求；`SIGTERM` / `SIGINT` 平滑排空在途请求 |

---

## 3. 模块架构与目录映射 / Service Architecture

源码位于仓库根目录 [backend/](../../../backend/README.md)：

| 目录 / 文件 | 职责说明 |
| --- | --- |
| `cmd/server/main.go` | 入口装配、数据库迁移、首次管理员引导、后台 Sweeper 启动与信号优雅停机 |
| `internal/config/config.go` | 环境变量加载与校验（数据库驱动、JWT/Token TTL、配额、SMTP、R2 凭据、默认 OTA 兜底） |
| `internal/security/security.go` | Argon2id 密码哈希与校验、HS256 JWT 签发/验签、6 位安全随机数、SHA-256 工具 |
| `internal/notify/sender.go` | 验证码发送抽象与 SMTP 实现（`DEV_MODE=true` 支持日志/响应输出 `dev_code` 便于联调） |
| `internal/storage/r2.go` | 纯标准库 AWS SigV4 `PresignPut` / `PresignGet` 与 S3 `DELETE` 实现（零第三方重型 SDK） |
| `internal/store/store.go` | 双数据库适配层（纯 Go SQLite WAL + `pgx/v5` PostgreSQL）、占位符转换与自动建表迁移 |
| `internal/store/models.go` | 领域模型定义（`User`、`Device`、`SyncTask`、`OTARelease` 等） |
| `internal/store/users.go` | 用户 CRUD、验证码防刷与消费、刷新令牌防重放轮换、管理员分页检索与状态/配额变更 |
| `internal/store/devices.go` | 6 位码申请/确认/原子领取、设备访问与刷新令牌轮换、设备改名与解绑 |
| `internal/store/sync_ota.go` | 配额事务扣减与返还、同步任务创建/列举/撤回/轮询/ACK、过期任务扫描与 OTA 清单读写 |
| `internal/api/server.go` | HTTP 路由注册、统一 JSON 编解码（`DisallowUnknownFields` + 体积限制）、CORS 与 Sweeper |
| `internal/api/middleware.go` | `requireUser`（用户 JWT 校验）、`requireAdmin`（管理员角色校验）、`requireDevice`（设备令牌校验） |
| `internal/api/*_handlers.go` | 分领域路由处理器：`auth`、`user`、`admin`、`device`、`sync_ota` |
| `Dockerfile` / `docker-compose.yml` | 多阶段轻量镜像构建与 PostgreSQL 16 生产编排（内存限制 128 MB） |

---

## 4. 数据库表结构 / Database Schema

同时兼容 **SQLite（零依赖本地开发/小规模部署，启用 WAL + 外键）** 与 **PostgreSQL（生产推荐）**，由 `store.Open()` 启动自动迁移：

| 表名 | 核心字段 | 索引与约束 |
| --- | --- | --- |
| `users` | `id`, `email`, `phone`, `password_hash`, `nickname`, `avatar_url`, `role` (`user`/`admin`), `status` (`active`/`disabled`/`deleted`), `quota_bytes` (默认 50 MiB), `used_bytes`, `max_devices` (默认 5), `created_at`, `updated_at`, `last_login_at` | `email`、`phone` 唯一约束 |
| `verification_codes` | `id`, `target`, `purpose` (`register`/`reset_password`), `code_hash`, `expires_at`, `consumed_at`, `created_at` | `idx_vc_target_purpose(target, purpose, created_at)` 用于 60s/日上限限频 |
| `user_sessions` | `id`, `user_id`, `refresh_hash`, `client_info`, `expires_at`, `revoked_at`, `created_at` | `refresh_hash` 唯一；外键级联删除 |
| `devices` | `id`, `device_uid`, `user_id`, `device_name`, `fw_version`, `token_hash`, `refresh_hash`, `ble_secret`, `last_seen_at`, `bound_at` | `device_uid` 唯一；用户注销时 `ON DELETE SET NULL` |
| `pairing_codes` | `code` (主键, 6 位), `device_uid`, `device_secret`, `user_id`, `device_name`, `status` (`pending`/`confirmed`/`claimed`), `expires_at`, `created_at` | 仅未过期且状态严格匹配时允许状态跃迁 |
| `sync_tasks` | `id`, `user_id`, `device_id`, `kind`, `object_key`, `filename`, `size_bytes`, `sha256`, `apply_now`, `params_json`, `status` (`pending`/`acked`/`cancelled`/`expired`), `created_at`, `acked_at`, `expires_at` | `idx_sync_device_status(device_id, status, created_at)` |
| `ota_releases` | `id`, `version`, `channel`, `notes`, `size_bytes`, `sha256`, `download_url`, `published_at`, `active` | 支持动态发布多版本，查询最新激活版本 |

---

## 5. REST API 契约总览 / REST API Reference

统一约定：
- 请求与响应均为 `application/json; charset=utf-8`（ACK 成功返回 `204 No Content`）。
- 错误响应格式：`{"ok": false, "error": "<error_code>", "msg": "<中文提示>"}`。
- 请求体严格校验未知字段（`DisallowUnknownFields`）并限制单请求最大字节数（`1 KiB–32 KiB`）。

| 分组 | 方法与路径 | 鉴权 | 说明 |
| --- | --- | --- | --- |
| **探活** | `GET /healthz` | 无 | 返回 `ok`、`r2_enabled` 与服务端 Unix 时间 |
| **认证** | `POST /api/v1/auth/send-code` | 无 | 发送注册或找回密码 6 位验证码（限频） |
| | `POST /api/v1/auth/register` | 无 | 验证码 + 密码注册，签发双令牌 |
| | `POST /api/v1/auth/login` | 无 | 账号密码登录，签发双令牌 |
| | `POST /api/v1/auth/refresh` | 无 | 轮换 Refresh Token（防重放检测） |
| | `POST /api/v1/auth/logout` | 无 | 撤销当前 Refresh Token 会话 |
| | `POST /api/v1/auth/reset-password` | 无 | 验证码重置密码并吊销旧会话 |
| **用户** | `GET /api/v1/users/me` | User JWT | 返回个人资料、角色、状态、配额与已绑定设备数 |
| | `PATCH /api/v1/users/me` | User JWT | 更新 `nickname`、`avatar_url` |
| | `POST /api/v1/users/me/password` | User JWT | 校验旧密码并更新密码 |
| | `DELETE /api/v1/users/me` | User JWT | 校验密码后注销账号并级联清理数据与 R2 对象 |
| **管理** | `GET /api/v1/admin/stats` | Admin JWT | 总用户数、活跃/绑定设备数、待同步任务数、配额汇总 |
| | `GET /api/v1/admin/users` | Admin JWT | 支持 `q`、`status`、`page`、`page_size` 分页检索用户 |
| | `GET /api/v1/admin/users/{id}` | Admin JWT | 查询单用户及名下设备详情 |
| | `PATCH /api/v1/admin/users/{id}` | Admin JWT | 修改 `status`、`role`、`quota_bytes`、`max_devices` |
| | `POST /api/v1/admin/ota` | Admin JWT | 发布新版 OTA 记录（`version`/`notes`/`size`/`sha256`/`download_url`） |
| **设备** | `POST /api/v1/device/pair/request` | 无 | 墨水屏上报 `device_uid`、`fw_version` 申请 6 位绑定码与 `device_secret` |
| | `POST /api/v1/device/pair/confirm` | User JWT | App 输入 6 位码与设备名确认绑定 |
| | `POST /api/v1/device/pair/poll` | 无（`device_secret`） | 墨水屏轮询绑定状态，成功后领取设备双令牌、`ble_secret` 与 `account_hint` |
| | `POST /api/v1/device/token/refresh` | 无（设备 Refresh） | 墨水屏单次轮换设备 `access_token` 与 `refresh_token` |
| | `GET /api/v1/devices` | User JWT | 列出当前账号所有已绑定设备 |
| | `PATCH /api/v1/devices/{id}` | User JWT | 修改设备名称 |
| | `DELETE /api/v1/devices/{id}` | User JWT | 解绑设备并清理挂起任务与 R2 对象 |
| | `GET /api/v1/devices/{id}/ble-secret` | User JWT | 获取 64 位 Hex `ble_secret`（供 App 构造 BLE HMAC 唤醒指令） |
| **同步与 OTA** | `POST /api/v1/sync/presign` | User JWT | 校验配额与参数，签发 R2 短期 PUT URL 与 `object_key` |
| | `POST /api/v1/sync/tasks` | User JWT | 创建同步任务并事务扣减用户临时配额 |
| | `GET /api/v1/sync/tasks` | User JWT | 查询当前用户的云同步任务列表 |
| | `DELETE /api/v1/sync/tasks/{id}` | User JWT | 撤回未拉取任务、删 R2 对象并返还配额 |
| | `GET /api/v1/sync/poll` | Device Token | 墨水屏拉取待处理任务清单及 R2 短期 GET 下载 URL |
| | `POST /api/v1/sync/ack` | Device Token | 墨水屏回报应用结果，返回 `204` 并异步删 R2 对象与释放配额 |
| | `GET /api/v1/ota/latest` | 无 | 返回最新稳定版 OTA 清单、更新日志、SHA-256 与直链 |

---

## 6. 安全、配置与部署运维 / Security & Deployment

### 6.1 环境变量配置清单（对照 `backend/.env.example`）
- **基础与安全**：`HTTP_PORT`（默认 `8080`）、`JWT_SECRET`（生产须 `≥ 32` 字符随机串）、`DEV_MODE`（生产务必 `false`）、`ADMIN_BOOTSTRAP_EMAIL` / `ADMIN_BOOTSTRAP_PASSWORD`。
- **数据库**：`DB_DRIVER`（`sqlite` 或 `postgres`）、`DB_DSN`（或 Docker Compose 内 `POSTGRES_PASSWORD`）。
- **通知**：`SMTP_HOST`、`SMTP_PORT`、`SMTP_USER`、`SMTP_PASSWORD`、`SMTP_FROM`。
- **对象存储（Cloudflare R2）**：`R2_ENDPOINT`、`R2_BUCKET`、`R2_REGION`（`auto`）、`R2_ACCESS_KEY_ID`、`R2_SECRET_ACCESS_KEY`、`R2_PUBLIC_DOMAIN`。
- **OTA 兜底**：`OTA_DEFAULT_VERSION`、`OTA_DEFAULT_URL`、`OTA_DEFAULT_SHA256`、`OTA_DEFAULT_SIZE`、`OTA_DEFAULT_NOTES`。

### 6.2 生产部署要求
1. 反向代理层（Caddy / Nginx / Cloudflare Tunnel）统一终结 TLS，仅向公网暴露 HTTPS（与固件 `cloud_sync_valid_url()` 强制 `https://` 契约一致）。
2. R2 Bucket 配置 7 天自动过期生命周期规则，作为后端 Sweeper 的双保险；同时对公共下载域名（如 `dl.inkflow.zhangbing.tech`）仅开放 OTA 前缀读取，同步图片保持私有并仅通过短期预签名 URL 访问。
3. 生产环境优先使用 `docker-compose.yml` 搭配 PostgreSQL 16，定期备份数据库卷。

---

## 7. 测试与验收标准 / Testing & Acceptance

1. **自动化单元测试与端到端集成测试**（位于 `backend/`）：
   ```sh
   cd backend
   go test -race -v ./...
   go build ./cmd/server
   ```
   - `internal/storage/r2_test.go`：验证 AWS SigV4 PUT/GET 预签名 URL 构造正确性。
   - `internal/api/api_test.go`：端到端覆盖注册限频、首用户管理员、登录与 Refresh 防重放、资料修改、6 位码绑定与 `ble_secret` 下发、设备令牌轮换、R2 预签名与超配额拦截、设备轮询与 ACK 删对象返配额、管理员搜索/封禁/OTA 发布、过期任务清理。
2. **线上联调核对项**：
   - 使用真实 Cloudflare R2 凭据验证 App `PUT` 直传与墨水屏 `GET` 直下均不经过 VPS 带宽；
   - 验证 `DEV_MODE=false` 时响应中绝不泄露 `dev_code`、`password_hash`、`token_hash` 或其他用户的 `ble_secret`。
