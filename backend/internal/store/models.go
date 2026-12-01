package store

import "errors"

var (
	ErrNotFound        = errors.New("not found")
	ErrConflict        = errors.New("conflict")
	ErrQuotaExceeded   = errors.New("quota exceeded")
	ErrDeviceLimit     = errors.New("max bound devices reached")
	ErrInvalidCode     = errors.New("invalid or expired code")
	ErrRateLimited     = errors.New("rate limited")
	ErrTokenReused     = errors.New("refresh token reused")
	ErrAccountDisabled = errors.New("account disabled")
)

type User struct {
	ID           int64  `json:"id"`
	Email        string `json:"email,omitempty"`
	Phone        string `json:"phone,omitempty"`
	PasswordHash string `json:"-"`
	Nickname     string `json:"nickname"`
	AvatarURL    string `json:"avatar_url,omitempty"`
	Role         string `json:"role"`
	Status       string `json:"status"`
	QuotaBytes   int64  `json:"quota_bytes"`
	UsedBytes    int64  `json:"used_bytes"`
	MaxDevices   int    `json:"max_devices"`
	DeviceCount  int    `json:"device_count,omitempty"`
	CreatedAt    int64  `json:"created_at"`
	UpdatedAt    int64  `json:"updated_at"`
	LastLoginAt  int64  `json:"last_login_at,omitempty"`
}

type UserSession struct {
	ID          int64
	UserID      int64
	RefreshHash string
	ClientInfo  string
	ExpiresAt   int64
	RevokedAt   int64
	CreatedAt   int64
}

type Device struct {
	ID          int64  `json:"id"`
	DeviceUID   string `json:"device_uid"`
	UserID      int64  `json:"user_id,omitempty"`
	DeviceName  string `json:"device_name"`
	FWVersion   string `json:"fw_version,omitempty"`
	TokenHash   string `json:"-"`
	RefreshHash string `json:"-"`
	BLESecret   string `json:"-"`
	LastSeenAt  int64  `json:"last_seen_at,omitempty"`
	BoundAt     int64  `json:"bound_at,omitempty"`
}

type PairingCode struct {
	Code         string
	DeviceUID    string
	DeviceSecret string
	UserID       int64
	DeviceName   string
	Status       string // pending | confirmed | claimed
	ExpiresAt    int64
	CreatedAt    int64
}

type SyncTask struct {
	ID         string `json:"task_id"`
	UserID     int64  `json:"-"`
	DeviceID   int64  `json:"device_id"`
	Kind       string `json:"kind"`
	ObjectKey  string `json:"-"`
	Filename   string `json:"filename"`
	SizeBytes  int64  `json:"size"`
	SHA256     string `json:"sha256"`
	ApplyNow   bool   `json:"apply_immediately"`
	ParamsJSON string `json:"-"`
	Status     string `json:"status"` // pending | acked | cancelled | expired | failed
	CreatedAt  int64  `json:"created_at"`
	AckedAt    int64  `json:"acked_at,omitempty"`
	ExpiresAt  int64  `json:"expires_at"`
}

type OTARelease struct {
	ID          int64  `json:"id"`
	Version     string `json:"version"`
	Channel     string `json:"channel"`
	Notes       string `json:"notes"`
	SizeBytes   int64  `json:"size"`
	SHA256      string `json:"sha256"`
	DownloadURL string `json:"download_url"`
	PublishedAt int64  `json:"published_at"`
	Active      bool   `json:"active"`
}
