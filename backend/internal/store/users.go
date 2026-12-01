package store

import (
	"context"
	"database/sql"
	"strings"
)

func scanUser(row interface{ Scan(...any) error }) (User, error) {
	var u User
	var email, phone sql.NullString
	err := row.Scan(
		&u.ID, &email, &phone, &u.PasswordHash, &u.Nickname, &u.AvatarURL,
		&u.Role, &u.Status, &u.QuotaBytes, &u.UsedBytes, &u.MaxDevices,
		&u.CreatedAt, &u.UpdatedAt, &u.LastLoginAt,
	)
	if err != nil {
		return u, err
	}
	u.Email = email.String
	u.Phone = phone.String
	return u, nil
}

func (s *Store) SaveVerificationCode(ctx context.Context, target, purpose, codeHash string, now, expiresAt int64) error {
	var recentCount int
	err := s.db.QueryRowContext(ctx, s.q(
		`SELECT COUNT(*) FROM verification_codes WHERE target = ? AND purpose = ? AND created_at > ?`),
		target, purpose, now-60).Scan(&recentCount)
	if err != nil {
		return err
	}
	if recentCount > 0 {
		return ErrRateLimited
	}
	var dailyCount int
	err = s.db.QueryRowContext(ctx, s.q(
		`SELECT COUNT(*) FROM verification_codes WHERE target = ? AND created_at > ?`),
		target, now-86400).Scan(&dailyCount)
	if err != nil {
		return err
	}
	if dailyCount >= 15 {
		return ErrRateLimited
	}
	_, err = s.db.ExecContext(ctx, s.q(
		`INSERT INTO verification_codes (target, purpose, code_hash, expires_at, consumed_at, created_at)
		 VALUES (?, ?, ?, ?, 0, ?)`),
		target, purpose, codeHash, expiresAt, now)
	return err
}

func (s *Store) ConsumeVerificationCode(ctx context.Context, target, purpose, codeHash string, now int64) error {
	var id int64
	var expectedHash string
	var expiresAt, consumedAt int64
	err := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, code_hash, expires_at, consumed_at FROM verification_codes
		 WHERE target = ? AND purpose = ? ORDER BY id DESC LIMIT 1`),
		target, purpose).Scan(&id, &expectedHash, &expiresAt, &consumedAt)
	if err == sql.ErrNoRows {
		return ErrInvalidCode
	}
	if err != nil {
		return err
	}
	if consumedAt != 0 || now > expiresAt || expectedHash != codeHash {
		return ErrInvalidCode
	}
	res, err := s.db.ExecContext(ctx, s.q(
		`UPDATE verification_codes SET consumed_at = ? WHERE id = ? AND consumed_at = 0`),
		now, id)
	if err != nil {
		return err
	}
	rows, _ := res.RowsAffected()
	if rows == 0 {
		return ErrInvalidCode
	}
	return nil
}

func (s *Store) CreateUser(ctx context.Context, email, phone, passwordHash, nickname, role string, quotaBytes int64, maxDevices int, now int64) (User, error) {
	if nickname == "" {
		nickname = "mogo 用户"
	}
	if role == "" {
		role = "user"
	}
	id, err := s.insertReturningID(ctx, s.db,
		`INSERT INTO users (email, phone, password_hash, nickname, role, status, quota_bytes, used_bytes, max_devices, created_at, updated_at)
		 VALUES (?, ?, ?, ?, ?, 'active', ?, 0, ?, ?, ?)`,
		nullStr(email), nullStr(phone), passwordHash, nickname, role, quotaBytes, maxDevices, now, now)
	if err != nil {
		if isUniqueErr(err) {
			return User{}, ErrConflict
		}
		return User{}, err
	}
	return s.GetUserByID(ctx, id)
}

func (s *Store) GetUserByID(ctx context.Context, id int64) (User, error) {
	row := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, email, phone, password_hash, nickname, avatar_url, role, status, quota_bytes, used_bytes, max_devices, created_at, updated_at, last_login_at
		 FROM users WHERE id = ? AND status != 'deleted'`), id)
	u, err := scanUser(row)
	if err == sql.ErrNoRows {
		return u, ErrNotFound
	}
	if err != nil {
		return u, err
	}
	_ = s.db.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM devices WHERE user_id = ?`), u.ID).Scan(&u.DeviceCount)
	return u, nil
}

func (s *Store) GetUserByIdentifier(ctx context.Context, identifier string) (User, error) {
	idNorm := strings.TrimSpace(strings.ToLower(identifier))
	row := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, email, phone, password_hash, nickname, avatar_url, role, status, quota_bytes, used_bytes, max_devices, created_at, updated_at, last_login_at
		 FROM users WHERE (LOWER(email) = ? OR phone = ?) AND status != 'deleted'`), idNorm, strings.TrimSpace(identifier))
	u, err := scanUser(row)
	if err == sql.ErrNoRows {
		return u, ErrNotFound
	}
	return u, err
}

func (s *Store) UpdateLastLogin(ctx context.Context, userID, now int64) error {
	_, err := s.db.ExecContext(ctx, s.q(`UPDATE users SET last_login_at = ?, updated_at = ? WHERE id = ?`), now, now, userID)
	return err
}

func (s *Store) UpdateUserProfile(ctx context.Context, userID int64, nickname, avatarURL *string, now int64) (User, error) {
	u, err := s.GetUserByID(ctx, userID)
	if err != nil {
		return u, err
	}
	nextNick := u.Nickname
	if nickname != nil && strings.TrimSpace(*nickname) != "" {
		nextNick = strings.TrimSpace(*nickname)
	}
	nextAvatar := u.AvatarURL
	if avatarURL != nil {
		nextAvatar = strings.TrimSpace(*avatarURL)
	}
	_, err = s.db.ExecContext(ctx, s.q(`UPDATE users SET nickname = ?, avatar_url = ?, updated_at = ? WHERE id = ?`),
		nextNick, nextAvatar, now, userID)
	if err != nil {
		return u, err
	}
	return s.GetUserByID(ctx, userID)
}

func (s *Store) UpdateUserPassword(ctx context.Context, userID int64, newHash string, now int64) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, s.q(`UPDATE users SET password_hash = ?, updated_at = ? WHERE id = ?`), newHash, now, userID); err != nil {
		return err
	}
	if _, err := tx.ExecContext(ctx, s.q(`UPDATE user_sessions SET revoked_at = ? WHERE user_id = ? AND revoked_at = 0`), now, userID); err != nil {
		return err
	}
	return tx.Commit()
}

func (s *Store) DeleteUserAccount(ctx context.Context, userID, now int64) ([]string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, err
	}
	defer tx.Rollback()

	rows, err := tx.QueryContext(ctx, s.q(`SELECT object_key FROM sync_tasks WHERE user_id = ? AND status = 'pending'`), userID)
	if err != nil {
		return nil, err
	}
	var keys []string
	for rows.Next() {
		var k string
		if err := rows.Scan(&k); err == nil && k != "" {
			keys = append(keys, k)
		}
	}
	rows.Close()

	if _, err := tx.ExecContext(ctx, s.q(`UPDATE sync_tasks SET status = 'cancelled' WHERE user_id = ? AND status = 'pending'`), userID); err != nil {
		return nil, err
	}
	if _, err := tx.ExecContext(ctx, s.q(`UPDATE devices SET user_id = NULL, token_hash = '', refresh_hash = '', ble_secret = '' WHERE user_id = ?`), userID); err != nil {
		return nil, err
	}
	if _, err := tx.ExecContext(ctx, s.q(`UPDATE user_sessions SET revoked_at = ? WHERE user_id = ? AND revoked_at = 0`), now, userID); err != nil {
		return nil, err
	}
	if _, err := tx.ExecContext(ctx, s.q(`UPDATE users SET status = 'deleted', email = NULL, phone = NULL, used_bytes = 0, updated_at = ? WHERE id = ?`), now, userID); err != nil {
		return nil, err
	}
	return keys, tx.Commit()
}

func (s *Store) CreateSession(ctx context.Context, userID int64, refreshHash, clientInfo string, expiresAt, now int64) error {
	_, err := s.insertReturningID(ctx, s.db,
		`INSERT INTO user_sessions (user_id, refresh_hash, client_info, expires_at, revoked_at, created_at)
		 VALUES (?, ?, ?, ?, 0, ?)`,
		userID, refreshHash, clientInfo, expiresAt, now)
	return err
}

func (s *Store) RotateSession(ctx context.Context, oldHash, newHash string, newExpiresAt, now int64) (User, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return User{}, err
	}
	defer tx.Rollback()

	var sess UserSession
	err = tx.QueryRowContext(ctx, s.q(
		`SELECT id, user_id, refresh_hash, client_info, expires_at, revoked_at, created_at
		 FROM user_sessions WHERE refresh_hash = ?`), oldHash).
		Scan(&sess.ID, &sess.UserID, &sess.RefreshHash, &sess.ClientInfo, &sess.ExpiresAt, &sess.RevokedAt, &sess.CreatedAt)
	if err == sql.ErrNoRows {
		return User{}, ErrNotFound
	}
	if err != nil {
		return User{}, err
	}
	if sess.RevokedAt != 0 {
		// 检测到刷新令牌被重放，撤销该用户全部活动会话。/ Revoke all sessions on refresh reuse.
		_, _ = tx.ExecContext(ctx, s.q(`UPDATE user_sessions SET revoked_at = ? WHERE user_id = ? AND revoked_at = 0`), now, sess.UserID)
		_ = tx.Commit()
		return User{}, ErrTokenReused
	}
	if now > sess.ExpiresAt {
		return User{}, ErrInvalidCode
	}

	if _, err := tx.ExecContext(ctx, s.q(`UPDATE user_sessions SET revoked_at = ? WHERE id = ?`), now, sess.ID); err != nil {
		return User{}, err
	}
	if _, err := s.insertReturningID(ctx, tx,
		`INSERT INTO user_sessions (user_id, refresh_hash, client_info, expires_at, revoked_at, created_at)
		 VALUES (?, ?, ?, ?, 0, ?)`,
		sess.UserID, newHash, sess.ClientInfo, newExpiresAt, now); err != nil {
		return User{}, err
	}
	if err := tx.Commit(); err != nil {
		return User{}, err
	}
	u, err := s.GetUserByID(ctx, sess.UserID)
	if err != nil {
		return User{}, err
	}
	if u.Status != "active" {
		return User{}, ErrAccountDisabled
	}
	return u, nil
}

func (s *Store) RevokeSession(ctx context.Context, refreshHash string, now int64) error {
	_, err := s.db.ExecContext(ctx, s.q(`UPDATE user_sessions SET revoked_at = ? WHERE refresh_hash = ? AND revoked_at = 0`), now, refreshHash)
	return err
}

func (s *Store) ListUsers(ctx context.Context, query, status string, page, pageSize int) ([]User, int, error) {
	if page < 1 {
		page = 1
	}
	if pageSize < 1 || pageSize > 100 {
		pageSize = 20
	}
	where := "WHERE status != 'deleted'"
	var args []any
	if status != "" && status != "all" {
		where += " AND status = ?"
		args = append(args, status)
	}
	if q := strings.TrimSpace(strings.ToLower(query)); q != "" {
		like := "%" + q + "%"
		where += " AND (LOWER(COALESCE(email,'')) LIKE ? OR COALESCE(phone,'') LIKE ? OR LOWER(nickname) LIKE ?)"
		args = append(args, like, like, like)
	}

	var total int
	if err := s.db.QueryRowContext(ctx, s.q("SELECT COUNT(*) FROM users "+where), args...).Scan(&total); err != nil {
		return nil, 0, err
	}

	offset := (page - 1) * pageSize
	queryArgs := append(append([]any{}, args...), pageSize, offset)
	rows, err := s.db.QueryContext(ctx, s.q(
		`SELECT u.id, u.email, u.phone, u.password_hash, u.nickname, u.avatar_url, u.role, u.status,
		        u.quota_bytes, u.used_bytes, u.max_devices, u.created_at, u.updated_at, u.last_login_at,
		        (SELECT COUNT(*) FROM devices d WHERE d.user_id = u.id) AS dev_cnt
		 FROM users u `+where+` ORDER BY u.id DESC LIMIT ? OFFSET ?`), queryArgs...)
	if err != nil {
		return nil, 0, err
	}
	defer rows.Close()

	var list []User
	for rows.Next() {
		var u User
		var email, phone sql.NullString
		if err := rows.Scan(
			&u.ID, &email, &phone, &u.PasswordHash, &u.Nickname, &u.AvatarURL,
			&u.Role, &u.Status, &u.QuotaBytes, &u.UsedBytes, &u.MaxDevices,
			&u.CreatedAt, &u.UpdatedAt, &u.LastLoginAt, &u.DeviceCount,
		); err != nil {
			return nil, 0, err
		}
		u.Email = email.String
		u.Phone = phone.String
		list = append(list, u)
	}
	return list, total, rows.Err()
}

func (s *Store) AdminUpdateUser(ctx context.Context, userID int64, status, role *string, quotaBytes *int64, maxDevices *int, now int64) (User, error) {
	u, err := s.GetUserByID(ctx, userID)
	if err != nil {
		return u, err
	}
	nextStatus := u.Status
	if status != nil && (*status == "active" || *status == "disabled") {
		nextStatus = *status
	}
	nextRole := u.Role
	if role != nil && (*role == "user" || *role == "admin") {
		nextRole = *role
	}
	nextQuota := u.QuotaBytes
	if quotaBytes != nil && *quotaBytes >= 0 {
		nextQuota = *quotaBytes
	}
	nextMaxDevs := u.MaxDevices
	if maxDevices != nil && *maxDevices >= 0 && *maxDevices <= 50 {
		nextMaxDevs = *maxDevices
	}

	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return u, err
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, s.q(
		`UPDATE users SET status = ?, role = ?, quota_bytes = ?, max_devices = ?, updated_at = ? WHERE id = ?`),
		nextStatus, nextRole, nextQuota, nextMaxDevs, now, userID); err != nil {
		return u, err
	}
	if nextStatus == "disabled" {
		_, _ = tx.ExecContext(ctx, s.q(`UPDATE user_sessions SET revoked_at = ? WHERE user_id = ? AND revoked_at = 0`), now, userID)
	}
	if err := tx.Commit(); err != nil {
		return u, err
	}
	return s.GetUserByID(ctx, userID)
}

func (s *Store) EnsureBootstrapAdmin(ctx context.Context, email, passwordHash string, quotaBytes int64, maxDevices int, now int64) error {
	if email == "" || passwordHash == "" {
		return nil
	}
	_, err := s.GetUserByIdentifier(ctx, email)
	if err == nil {
		_, err = s.db.ExecContext(ctx, s.q(`UPDATE users SET role = 'admin', updated_at = ? WHERE LOWER(email) = ?`), now, strings.ToLower(email))
		return err
	}
	if err != ErrNotFound {
		return err
	}
	_, err = s.CreateUser(ctx, strings.ToLower(email), "", passwordHash, "管理员", "admin", quotaBytes, maxDevices, now)
	return err
}

func (s *Store) IsFirstUser(ctx context.Context) (bool, error) {
	var cnt int
	if err := s.db.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM users`)).Scan(&cnt); err != nil {
		return false, err
	}
	return cnt == 0, nil
}

func (s *Store) CountUsersAndDevices(ctx context.Context) (users int, activeUsers int, devices int, pendingTasks int) {
	_ = s.db.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM users WHERE status != 'deleted'`)).Scan(&users)
	_ = s.db.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM users WHERE status = 'active'`)).Scan(&activeUsers)
	_ = s.db.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM devices WHERE user_id IS NOT NULL`)).Scan(&devices)
	_ = s.db.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM sync_tasks WHERE status = 'pending'`)).Scan(&pendingTasks)
	return
}

func (s *Store) ExpireOldCodes(ctx context.Context, now int64) {
	_, _ = s.db.ExecContext(ctx, s.q(`DELETE FROM verification_codes WHERE expires_at < ?`), now-86400)
	_, _ = s.db.ExecContext(ctx, s.q(`DELETE FROM pairing_codes WHERE expires_at < ?`), now)
	_, _ = s.db.ExecContext(ctx, s.q(`DELETE FROM user_sessions WHERE expires_at < ?`), now-86400)
}
