package config

import (
	"fmt"
	"os"
	"strconv"
	"strings"
	"time"
)

type Config struct {
	ListenAddr      string
	DBDriver        string // "sqlite" | "postgres"
	DSN             string
	JWTSecret       string
	AccessTokenTTL  time.Duration
	RefreshTokenTTL time.Duration
	DeviceTokenTTL  time.Duration
	TaskTTL         time.Duration
	DefaultQuota    int64
	DefaultMaxDevs  int

	// Optional bootstrap admin on first start
	AdminEmail    string
	AdminPassword string

	// SMTP verification code delivery (optional; logs in dev when empty)
	SMTPHost     string
	SMTPPort     int
	SMTPUser     string
	SMTPPassword string
	SMTPFrom     string
	DevMode      bool

	// Cloudflare R2 / S3-compatible object storage
	R2Endpoint     string // e.g. https://<account_id>.r2.cloudflarestorage.com
	R2Bucket       string
	R2Region       string // "auto" for Cloudflare R2
	R2AccessKeyID  string
	R2SecretKey    string
	R2PublicDomain string // Optional CDN/custom domain for GET (e.g. https://dl.inkflow.zhangbing.tech)
	PresignPutTTL  time.Duration
	PresignGetTTL  time.Duration

	// Default OTA manifest fallback when DB has no published release
	DefaultOTAVersion string
	DefaultOTAURL     string
	DefaultOTASHA256  string
	DefaultOTASize    int64
	DefaultOTANotes   string
}

func Load() (Config, error) {
	cfg := Config{
		ListenAddr:      envStr("PORT_ADDR", ":8080"),
		DBDriver:        strings.ToLower(envStr("DB_DRIVER", "sqlite")),
		DSN:             envStr("DB_DSN", "./data/mogo-cloud.db"),
		JWTSecret:       os.Getenv("JWT_SECRET"),
		AccessTokenTTL:  envDuration("ACCESS_TOKEN_TTL", 2*time.Hour),
		RefreshTokenTTL: envDuration("REFRESH_TOKEN_TTL", 30*24*time.Hour),
		DeviceTokenTTL:  envDuration("DEVICE_TOKEN_TTL", 24*time.Hour),
		TaskTTL:         envDuration("SYNC_TASK_TTL", 7*24*time.Hour),
		DefaultQuota:    envInt64("DEFAULT_USER_QUOTA_BYTES", 50*1024*1024),
		DefaultMaxDevs:  int(envInt64("DEFAULT_MAX_DEVICES", 5)),

		AdminEmail:    strings.TrimSpace(os.Getenv("ADMIN_BOOTSTRAP_EMAIL")),
		AdminPassword: os.Getenv("ADMIN_BOOTSTRAP_PASSWORD"),

		SMTPHost:     strings.TrimSpace(os.Getenv("SMTP_HOST")),
		SMTPPort:     int(envInt64("SMTP_PORT", 587)),
		SMTPUser:     strings.TrimSpace(os.Getenv("SMTP_USER")),
		SMTPPassword: os.Getenv("SMTP_PASSWORD"),
		SMTPFrom:     strings.TrimSpace(os.Getenv("SMTP_FROM")),
		DevMode:      envBool("DEV_MODE", false),

		R2Endpoint:     strings.TrimRight(strings.TrimSpace(os.Getenv("R2_ENDPOINT")), "/"),
		R2Bucket:       strings.TrimSpace(os.Getenv("R2_BUCKET")),
		R2Region:       envStr("R2_REGION", "auto"),
		R2AccessKeyID:  strings.TrimSpace(os.Getenv("R2_ACCESS_KEY_ID")),
		R2SecretKey:    strings.TrimSpace(os.Getenv("R2_SECRET_ACCESS_KEY")),
		R2PublicDomain: strings.TrimRight(strings.TrimSpace(os.Getenv("R2_PUBLIC_DOMAIN")), "/"),
		PresignPutTTL:  envDuration("PRESIGN_PUT_TTL", 5*time.Minute),
		PresignGetTTL:  envDuration("PRESIGN_GET_TTL", 15*time.Minute),

		DefaultOTAVersion: strings.TrimSpace(os.Getenv("OTA_DEFAULT_VERSION")),
		DefaultOTAURL:     strings.TrimSpace(os.Getenv("OTA_DEFAULT_URL")),
		DefaultOTASHA256:  strings.TrimSpace(os.Getenv("OTA_DEFAULT_SHA256")),
		DefaultOTASize:    envInt64("OTA_DEFAULT_SIZE", 0),
		DefaultOTANotes:   strings.TrimSpace(os.Getenv("OTA_DEFAULT_NOTES")),
	}

	if port := strings.TrimSpace(os.Getenv("PORT")); port != "" {
		cfg.ListenAddr = ":" + strings.TrimPrefix(port, ":")
	}

	if cfg.DBDriver != "sqlite" && cfg.DBDriver != "postgres" {
		return cfg, fmt.Errorf("unsupported DB_DRIVER %q (must be sqlite or postgres)", cfg.DBDriver)
	}
	if len(cfg.JWTSecret) < 16 {
		if cfg.DevMode {
			cfg.JWTSecret = "mogo-cloud-dev-insecure-secret-change-me"
		} else {
			return cfg, fmt.Errorf("JWT_SECRET must be at least 16 characters")
		}
	}
	return cfg, nil
}

func envStr(key, fallback string) string {
	if v := strings.TrimSpace(os.Getenv(key)); v != "" {
		return v
	}
	return fallback
}

func envBool(key string, fallback bool) bool {
	v := strings.TrimSpace(os.Getenv(key))
	if v == "" {
		return fallback
	}
	b, err := strconv.ParseBool(v)
	if err != nil {
		return fallback
	}
	return b
}

func envInt64(key string, fallback int64) int64 {
	v := strings.TrimSpace(os.Getenv(key))
	if v == "" {
		return fallback
	}
	n, err := strconv.ParseInt(v, 10, 64)
	if err != nil {
		return fallback
	}
	return n
}

func envDuration(key string, fallback time.Duration) time.Duration {
	v := strings.TrimSpace(os.Getenv(key))
	if v == "" {
		return fallback
	}
	d, err := time.ParseDuration(v)
	if err != nil || d <= 0 {
		return fallback
	}
	return d
}
