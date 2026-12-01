# mogo-cloud 轻量后端控制面

面向 `mogo-e4p` 墨水屏与伴侣 App 的轻量 Go 后端（400 GB VPS 控制面：只跑 JSON 与认证，二进制图片/固件直走 Cloudflare R2）。

## 核心能力

- **认证与账号体系**：邮箱/手机验证码注册（60s 防刷 + 日上限）、Argon2id 密码哈希、JWT（2h）+ 轮换 Refresh Token（30d，防重放吊销）、忘记密码重置、个人资料修改、修改密码与账号注销。
- **管理员用户管理**：`GET /api/v1/admin/stats`、分页搜索 `GET /api/v1/admin/users`、详情 `GET /api/v1/admin/users/{id}`、封禁/解封/配额与设备上限调整 `PATCH /api/v1/admin/users/{id}`、OTA 发布 `POST /api/v1/admin/ota`。
- **6 位码设备绑定与 BLE 密钥下发**：`pair/request` → `pair/confirm` → `pair/poll`（原子 `confirmed -> claimed`）、单次轮换设备刷新令牌、设备列表/改名/解绑、获取 `ble_secret`。
- **R2 预签名控制面**：纯标准库 AWS SigV4 签发 PUT/GET 直传链接（50 MB 默认用户临时配额）、设备轮询 `GET /api/v1/sync/poll`、确认 `POST /api/v1/sync/ack`（返回 `204` 并异步删 R2 对象与释放配额）、10 分钟周期清理过期任务。

## 本地运行（零依赖 SQLite 模式）

```sh
DEV_MODE=true DB_DRIVER=sqlite DB_DSN=./data/dev.db go run ./cmd/server
```

## 生产部署（Docker Compose + PostgreSQL）

```sh
cp .env.example .env
# 编辑 .env 填写 JWT_SECRET 与 R2 凭据
docker compose up -d --build
```
