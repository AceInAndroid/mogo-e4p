package store

import (
	"context"
	"database/sql"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	_ "github.com/jackc/pgx/v5/stdlib"
	_ "modernc.org/sqlite"
)

type Store struct {
	db     *sql.DB
	driver string // "sqlite" | "postgres"
}

func Open(driver, dsn string) (*Store, error) {
	var sqlDriver string
	switch driver {
	case "sqlite":
		sqlDriver = "sqlite"
		if dsn != ":memory:" && !strings.HasPrefix(dsn, "file:") {
			if dir := filepath.Dir(dsn); dir != "" && dir != "." {
				if err := os.MkdirAll(dir, 0o755); err != nil {
					return nil, err
				}
			}
		}
	case "postgres":
		sqlDriver = "pgx"
	default:
		return nil, fmt.Errorf("unsupported driver %q", driver)
	}

	db, err := sql.Open(sqlDriver, dsn)
	if err != nil {
		return nil, err
	}
	if driver == "sqlite" {
		db.SetMaxOpenConns(1) // avoid SQLITE_BUSY under concurrent writes
		if _, err := db.Exec(`PRAGMA journal_mode=WAL; PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000;`); err != nil {
			db.Close()
			return nil, err
		}
	} else {
		db.SetMaxOpenConns(15)
		db.SetMaxIdleConns(5)
		db.SetConnMaxLifetime(30 * time.Minute)
	}

	s := &Store{db: db, driver: driver}
	if err := s.migrate(context.Background()); err != nil {
		db.Close()
		return nil, err
	}
	return s, nil
}

func (s *Store) Close() error {
	if s == nil || s.db == nil {
		return nil
	}
	return s.db.Close()
}

func (s *Store) q(query string) string {
	if s.driver != "postgres" {
		return query
	}
	var b strings.Builder
	b.Grow(len(query) + 16)
	idx := 1
	for i := 0; i < len(query); i++ {
		if query[i] == '?' {
			b.WriteByte('$')
			b.WriteString(strconv.Itoa(idx))
			idx++
		} else {
			b.WriteByte(query[i])
		}
	}
	return b.String()
}

func (s *Store) migrate(ctx context.Context) error {
	stmts := sqliteDDL
	if s.driver == "postgres" {
		stmts = postgresDDL
	}
	for _, stmt := range stmts {
		if _, err := s.db.ExecContext(ctx, stmt); err != nil {
			return fmt.Errorf("migrate failed: %w", err)
		}
	}
	return nil
}

var sqliteDDL = []string{
	`CREATE TABLE IF NOT EXISTS users (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		email TEXT UNIQUE,
		phone TEXT UNIQUE,
		password_hash TEXT NOT NULL,
		nickname TEXT NOT NULL DEFAULT 'mogo 用户',
		avatar_url TEXT NOT NULL DEFAULT '',
		role TEXT NOT NULL DEFAULT 'user',
		status TEXT NOT NULL DEFAULT 'active',
		quota_bytes INTEGER NOT NULL DEFAULT 52428800,
		used_bytes INTEGER NOT NULL DEFAULT 0,
		max_devices INTEGER NOT NULL DEFAULT 5,
		created_at INTEGER NOT NULL,
		updated_at INTEGER NOT NULL,
		last_login_at INTEGER NOT NULL DEFAULT 0
	);`,
	`CREATE TABLE IF NOT EXISTS verification_codes (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		target TEXT NOT NULL,
		purpose TEXT NOT NULL,
		code_hash TEXT NOT NULL,
		expires_at INTEGER NOT NULL,
		consumed_at INTEGER NOT NULL DEFAULT 0,
		created_at INTEGER NOT NULL
	);`,
	`CREATE INDEX IF NOT EXISTS idx_vc_target_purpose ON verification_codes(target, purpose, created_at);`,
	`CREATE TABLE IF NOT EXISTS user_sessions (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
		refresh_hash TEXT NOT NULL UNIQUE,
		client_info TEXT NOT NULL DEFAULT '',
		expires_at INTEGER NOT NULL,
		revoked_at INTEGER NOT NULL DEFAULT 0,
		created_at INTEGER NOT NULL
	);`,
	`CREATE TABLE IF NOT EXISTS devices (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		device_uid TEXT NOT NULL UNIQUE,
		user_id INTEGER REFERENCES users(id) ON DELETE SET NULL,
		device_name TEXT NOT NULL DEFAULT 'mogo E-INK4 Plus',
		fw_version TEXT NOT NULL DEFAULT '',
		token_hash TEXT NOT NULL DEFAULT '',
		refresh_hash TEXT NOT NULL DEFAULT '',
		ble_secret TEXT NOT NULL DEFAULT '',
		last_seen_at INTEGER NOT NULL DEFAULT 0,
		bound_at INTEGER NOT NULL DEFAULT 0
	);`,
	`CREATE TABLE IF NOT EXISTS pairing_codes (
		code TEXT PRIMARY KEY,
		device_uid TEXT NOT NULL,
		device_secret TEXT NOT NULL,
		user_id INTEGER NOT NULL DEFAULT 0,
		device_name TEXT NOT NULL DEFAULT '',
		status TEXT NOT NULL DEFAULT 'pending',
		expires_at INTEGER NOT NULL,
		created_at INTEGER NOT NULL
	);`,
	`CREATE TABLE IF NOT EXISTS sync_tasks (
		id TEXT PRIMARY KEY,
		user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
		device_id INTEGER NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
		kind TEXT NOT NULL,
		object_key TEXT NOT NULL,
		filename TEXT NOT NULL,
		size_bytes INTEGER NOT NULL,
		sha256 TEXT NOT NULL,
		apply_now INTEGER NOT NULL DEFAULT 1,
		params_json TEXT NOT NULL DEFAULT '{}',
		status TEXT NOT NULL DEFAULT 'pending',
		created_at INTEGER NOT NULL,
		acked_at INTEGER NOT NULL DEFAULT 0,
		expires_at INTEGER NOT NULL
	);`,
	`CREATE INDEX IF NOT EXISTS idx_sync_device_status ON sync_tasks(device_id, status, created_at);`,
	`CREATE TABLE IF NOT EXISTS ota_releases (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		version TEXT NOT NULL,
		channel TEXT NOT NULL DEFAULT 'stable',
		notes TEXT NOT NULL DEFAULT '',
		size_bytes INTEGER NOT NULL,
		sha256 TEXT NOT NULL,
		download_url TEXT NOT NULL,
		published_at INTEGER NOT NULL,
		active INTEGER NOT NULL DEFAULT 1
	);`,
}

var postgresDDL = []string{
	`CREATE TABLE IF NOT EXISTS users (
		id BIGSERIAL PRIMARY KEY,
		email VARCHAR(128) UNIQUE,
		phone VARCHAR(32) UNIQUE,
		password_hash VARCHAR(255) NOT NULL,
		nickname VARCHAR(64) NOT NULL DEFAULT 'mogo 用户',
		avatar_url VARCHAR(512) NOT NULL DEFAULT '',
		role VARCHAR(16) NOT NULL DEFAULT 'user',
		status VARCHAR(16) NOT NULL DEFAULT 'active',
		quota_bytes BIGINT NOT NULL DEFAULT 52428800,
		used_bytes BIGINT NOT NULL DEFAULT 0,
		max_devices INT NOT NULL DEFAULT 5,
		created_at BIGINT NOT NULL,
		updated_at BIGINT NOT NULL,
		last_login_at BIGINT NOT NULL DEFAULT 0
	);`,
	`CREATE TABLE IF NOT EXISTS verification_codes (
		id BIGSERIAL PRIMARY KEY,
		target VARCHAR(128) NOT NULL,
		purpose VARCHAR(24) NOT NULL,
		code_hash VARCHAR(128) NOT NULL,
		expires_at BIGINT NOT NULL,
		consumed_at BIGINT NOT NULL DEFAULT 0,
		created_at BIGINT NOT NULL
	);`,
	`CREATE INDEX IF NOT EXISTS idx_vc_target_purpose ON verification_codes(target, purpose, created_at);`,
	`CREATE TABLE IF NOT EXISTS user_sessions (
		id BIGSERIAL PRIMARY KEY,
		user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
		refresh_hash VARCHAR(128) NOT NULL UNIQUE,
		client_info VARCHAR(128) NOT NULL DEFAULT '',
		expires_at BIGINT NOT NULL,
		revoked_at BIGINT NOT NULL DEFAULT 0,
		created_at BIGINT NOT NULL
	);`,
	`CREATE TABLE IF NOT EXISTS devices (
		id BIGSERIAL PRIMARY KEY,
		device_uid VARCHAR(64) NOT NULL UNIQUE,
		user_id BIGINT REFERENCES users(id) ON DELETE SET NULL,
		device_name VARCHAR(64) NOT NULL DEFAULT 'mogo E-INK4 Plus',
		fw_version VARCHAR(32) NOT NULL DEFAULT '',
		token_hash VARCHAR(128) NOT NULL DEFAULT '',
		refresh_hash VARCHAR(128) NOT NULL DEFAULT '',
		ble_secret VARCHAR(64) NOT NULL DEFAULT '',
		last_seen_at BIGINT NOT NULL DEFAULT 0,
		bound_at BIGINT NOT NULL DEFAULT 0
	);`,
	`CREATE TABLE IF NOT EXISTS pairing_codes (
		code CHAR(6) PRIMARY KEY,
		device_uid VARCHAR(64) NOT NULL,
		device_secret VARCHAR(128) NOT NULL,
		user_id BIGINT NOT NULL DEFAULT 0,
		device_name VARCHAR(64) NOT NULL DEFAULT '',
		status VARCHAR(16) NOT NULL DEFAULT 'pending',
		expires_at BIGINT NOT NULL,
		created_at BIGINT NOT NULL
	);`,
	`CREATE TABLE IF NOT EXISTS sync_tasks (
		id VARCHAR(32) PRIMARY KEY,
		user_id BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
		device_id BIGINT NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
		kind VARCHAR(32) NOT NULL,
		object_key VARCHAR(255) NOT NULL,
		filename VARCHAR(128) NOT NULL,
		size_bytes BIGINT NOT NULL,
		sha256 CHAR(64) NOT NULL,
		apply_now BOOLEAN NOT NULL DEFAULT TRUE,
		params_json TEXT NOT NULL DEFAULT '{}',
		status VARCHAR(16) NOT NULL DEFAULT 'pending',
		created_at BIGINT NOT NULL,
		acked_at BIGINT NOT NULL DEFAULT 0,
		expires_at BIGINT NOT NULL
	);`,
	`CREATE INDEX IF NOT EXISTS idx_sync_device_status ON sync_tasks(device_id, status, created_at);`,
	`CREATE TABLE IF NOT EXISTS ota_releases (
		id BIGSERIAL PRIMARY KEY,
		version VARCHAR(32) NOT NULL,
		channel VARCHAR(16) NOT NULL DEFAULT 'stable',
		notes TEXT NOT NULL DEFAULT '',
		size_bytes BIGINT NOT NULL,
		sha256 CHAR(64) NOT NULL,
		download_url TEXT NOT NULL,
		published_at BIGINT NOT NULL,
		active BOOLEAN NOT NULL DEFAULT TRUE
	);`,
}

func (s *Store) insertReturningID(ctx context.Context, exec interface {
	ExecContext(context.Context, string, ...any) (sql.Result, error)
	QueryRowContext(context.Context, string, ...any) *sql.Row
}, query string, args ...any) (int64, error) {
	if s.driver == "postgres" {
		var id int64
		err := exec.QueryRowContext(ctx, s.q(query+" RETURNING id"), args...).Scan(&id)
		return id, err
	}
	res, err := exec.ExecContext(ctx, s.q(query), args...)
	if err != nil {
		return 0, err
	}
	return res.LastInsertId()
}

func nullStr(v string) sql.NullString {
	if strings.TrimSpace(v) == "" {
		return sql.NullString{}
	}
	return sql.NullString{String: v, Valid: true}
}

func isUniqueErr(err error) bool {
	if err == nil {
		return false
	}
	msg := strings.ToLower(err.Error())
	return strings.Contains(msg, "unique") || strings.Contains(msg, "duplicate key")
}
