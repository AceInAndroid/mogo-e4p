package store

import (
	"context"
	"database/sql"
)

func (s *Store) CheckUserQuotaAndDevice(ctx context.Context, userID, deviceID, addBytes int64) (Device, error) {
	var u User
	var email, phone sql.NullString
	err := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, email, phone, password_hash, nickname, avatar_url, role, status, quota_bytes, used_bytes, max_devices, created_at, updated_at, last_login_at
		 FROM users WHERE id = ? AND status = 'active'`), userID).
		Scan(&u.ID, &email, &phone, &u.PasswordHash, &u.Nickname, &u.AvatarURL,
			&u.Role, &u.Status, &u.QuotaBytes, &u.UsedBytes, &u.MaxDevices,
			&u.CreatedAt, &u.UpdatedAt, &u.LastLoginAt)
	if err == sql.ErrNoRows {
		return Device{}, ErrAccountDisabled
	}
	if err != nil {
		return Device{}, err
	}
	if u.UsedBytes+addBytes > u.QuotaBytes {
		return Device{}, ErrQuotaExceeded
	}
	dev, err := s.GetDeviceByID(ctx, deviceID)
	if err != nil || dev.UserID != userID {
		return Device{}, ErrNotFound
	}
	return dev, nil
}

func (s *Store) CreateSyncTask(ctx context.Context, task SyncTask) (SyncTask, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return SyncTask{}, err
	}
	defer tx.Rollback()

	var quota, used int64
	var status string
	if err := tx.QueryRowContext(ctx, s.q(`SELECT quota_bytes, used_bytes, status FROM users WHERE id = ?`), task.UserID).
		Scan(&quota, &used, &status); err != nil {
		return SyncTask{}, err
	}
	if status != "active" {
		return SyncTask{}, ErrAccountDisabled
	}
	if used+task.SizeBytes > quota {
		return SyncTask{}, ErrQuotaExceeded
	}

	var devOwner sql.NullInt64
	if err := tx.QueryRowContext(ctx, s.q(`SELECT user_id FROM devices WHERE id = ?`), task.DeviceID).Scan(&devOwner); err != nil {
		if err == sql.ErrNoRows {
			return SyncTask{}, ErrNotFound
		}
		return SyncTask{}, err
	}
	if !devOwner.Valid || devOwner.Int64 != task.UserID {
		return SyncTask{}, ErrNotFound
	}

	if _, err := tx.ExecContext(ctx, s.q(`UPDATE users SET used_bytes = used_bytes + ? WHERE id = ?`), task.SizeBytes, task.UserID); err != nil {
		return SyncTask{}, err
	}
	if _, err := tx.ExecContext(ctx, s.q(
		`INSERT INTO sync_tasks (id, user_id, device_id, kind, object_key, filename, size_bytes, sha256, apply_now, params_json, status, created_at, acked_at, expires_at)
		 VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending', ?, 0, ?)`),
		task.ID, task.UserID, task.DeviceID, task.Kind, task.ObjectKey, task.Filename,
		task.SizeBytes, task.SHA256, task.ApplyNow, task.ParamsJSON, task.CreatedAt, task.ExpiresAt); err != nil {
		return SyncTask{}, err
	}
	if err := tx.Commit(); err != nil {
		return SyncTask{}, err
	}
	task.Status = "pending"
	return task, nil
}

func (s *Store) ListDeviceSyncTasks(ctx context.Context, deviceID int64, status string, now int64, limit int) ([]SyncTask, error) {
	if limit <= 0 || limit > 50 {
		limit = 20
	}
	query := `SELECT id, user_id, device_id, kind, object_key, filename, size_bytes, sha256, apply_now, params_json, status, created_at, acked_at, expires_at
	          FROM sync_tasks WHERE device_id = ?`
	args := []any{deviceID}
	if status != "" {
		query += ` AND status = ? AND expires_at > ?`
		args = append(args, status, now)
	}
	query += ` ORDER BY created_at ASC LIMIT ?`
	args = append(args, limit)

	rows, err := s.db.QueryContext(ctx, s.q(query), args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var list []SyncTask
	for rows.Next() {
		var t SyncTask
		if err := rows.Scan(&t.ID, &t.UserID, &t.DeviceID, &t.Kind, &t.ObjectKey, &t.Filename,
			&t.SizeBytes, &t.SHA256, &t.ApplyNow, &t.ParamsJSON, &t.Status, &t.CreatedAt, &t.AckedAt, &t.ExpiresAt); err != nil {
			return nil, err
		}
		list = append(list, t)
	}
	return list, rows.Err()
}

func (s *Store) ListUserSyncTasks(ctx context.Context, userID int64, deviceID int64, limit int) ([]SyncTask, error) {
	if limit <= 0 || limit > 50 {
		limit = 30
	}
	query := `SELECT id, user_id, device_id, kind, object_key, filename, size_bytes, sha256, apply_now, params_json, status, created_at, acked_at, expires_at
	          FROM sync_tasks WHERE user_id = ?`
	args := []any{userID}
	if deviceID > 0 {
		query += ` AND device_id = ?`
		args = append(args, deviceID)
	}
	query += ` ORDER BY created_at DESC LIMIT ?`
	args = append(args, limit)

	rows, err := s.db.QueryContext(ctx, s.q(query), args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var list []SyncTask
	for rows.Next() {
		var t SyncTask
		if err := rows.Scan(&t.ID, &t.UserID, &t.DeviceID, &t.Kind, &t.ObjectKey, &t.Filename,
			&t.SizeBytes, &t.SHA256, &t.ApplyNow, &t.ParamsJSON, &t.Status, &t.CreatedAt, &t.AckedAt, &t.ExpiresAt); err != nil {
			return nil, err
		}
		list = append(list, t)
	}
	return list, rows.Err()
}

func (s *Store) AckSyncTask(ctx context.Context, deviceID int64, taskID, nextStatus string, now int64) (string, error) {
	if nextStatus != "acked" && nextStatus != "failed" {
		nextStatus = "acked"
	}
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return "", err
	}
	defer tx.Rollback()

	var userID, sizeBytes int64
	var objKey, curStatus string
	err = tx.QueryRowContext(ctx, s.q(
		`SELECT user_id, object_key, size_bytes, status FROM sync_tasks WHERE id = ? AND device_id = ?`),
		taskID, deviceID).Scan(&userID, &objKey, &sizeBytes, &curStatus)
	if err == sql.ErrNoRows {
		return "", ErrNotFound
	}
	if err != nil {
		return "", err
	}
	if curStatus != "pending" {
		return "", nil // idempotent ACK
	}
	res, err := tx.ExecContext(ctx, s.q(
		`UPDATE sync_tasks SET status = ?, acked_at = ? WHERE id = ? AND status = 'pending'`),
		nextStatus, now, taskID)
	if err != nil {
		return "", err
	}
	n, _ := res.RowsAffected()
	if n > 0 && sizeBytes > 0 {
		_, _ = tx.ExecContext(ctx, s.q(
			`UPDATE users SET used_bytes = CASE WHEN used_bytes > ? THEN used_bytes - ? ELSE 0 END WHERE id = ?`),
			sizeBytes, sizeBytes, userID)
	}
	return objKey, tx.Commit()
}

func (s *Store) CancelSyncTask(ctx context.Context, userID int64, taskID string) (string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return "", err
	}
	defer tx.Rollback()

	var sizeBytes int64
	var objKey, curStatus string
	err = tx.QueryRowContext(ctx, s.q(
		`SELECT object_key, size_bytes, status FROM sync_tasks WHERE id = ? AND user_id = ?`),
		taskID, userID).Scan(&objKey, &sizeBytes, &curStatus)
	if err == sql.ErrNoRows {
		return "", ErrNotFound
	}
	if err != nil {
		return "", err
	}
	if curStatus != "pending" {
		return "", ErrConflict
	}
	res, err := tx.ExecContext(ctx, s.q(
		`UPDATE sync_tasks SET status = 'cancelled' WHERE id = ? AND status = 'pending'`), taskID)
	if err != nil {
		return "", err
	}
	n, _ := res.RowsAffected()
	if n > 0 && sizeBytes > 0 {
		_, _ = tx.ExecContext(ctx, s.q(
			`UPDATE users SET used_bytes = CASE WHEN used_bytes > ? THEN used_bytes - ? ELSE 0 END WHERE id = ?`),
			sizeBytes, sizeBytes, userID)
	}
	return objKey, tx.Commit()
}

func (s *Store) SweepExpiredSyncTasks(ctx context.Context, now int64) ([]string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, err
	}
	defer tx.Rollback()

	rows, err := tx.QueryContext(ctx, s.q(
		`SELECT id, user_id, object_key, size_bytes FROM sync_tasks WHERE status = 'pending' AND expires_at <= ? LIMIT 100`),
		now)
	if err != nil {
		return nil, err
	}
	type item struct {
		id     string
		userID int64
		key    string
		size   int64
	}
	var expired []item
	for rows.Next() {
		var it item
		if err := rows.Scan(&it.id, &it.userID, &it.key, &it.size); err == nil {
			expired = append(expired, it)
		}
	}
	rows.Close()
	if len(expired) == 0 {
		return nil, nil
	}

	var keys []string
	for _, it := range expired {
		res, err := tx.ExecContext(ctx, s.q(`UPDATE sync_tasks SET status = 'expired' WHERE id = ? AND status = 'pending'`), it.id)
		if err == nil {
			n, _ := res.RowsAffected()
			if n > 0 {
				if it.key != "" {
					keys = append(keys, it.key)
				}
				if it.size > 0 {
					_, _ = tx.ExecContext(ctx, s.q(
						`UPDATE users SET used_bytes = CASE WHEN used_bytes > ? THEN used_bytes - ? ELSE 0 END WHERE id = ?`),
						it.size, it.size, it.userID)
				}
			}
		}
	}
	return keys, tx.Commit()
}

func (s *Store) PublishOTARelease(ctx context.Context, rel OTARelease) (OTARelease, error) {
	if rel.Channel == "" {
		rel.Channel = "stable"
	}
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return OTARelease{}, err
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, s.q(`UPDATE ota_releases SET active = FALSE WHERE channel = ?`), rel.Channel); err != nil {
		return OTARelease{}, err
	}
	id, err := s.insertReturningID(ctx, tx,
		`INSERT INTO ota_releases (version, channel, notes, size_bytes, sha256, download_url, published_at, active)
		 VALUES (?, ?, ?, ?, ?, ?, ?, TRUE)`,
		rel.Version, rel.Channel, rel.Notes, rel.SizeBytes, rel.SHA256, rel.DownloadURL, rel.PublishedAt)
	if err != nil {
		return OTARelease{}, err
	}
	if err := tx.Commit(); err != nil {
		return OTARelease{}, err
	}
	rel.ID = id
	rel.Active = true
	return rel, nil
}

func (s *Store) GetLatestOTARelease(ctx context.Context, channel string) (OTARelease, error) {
	if channel == "" {
		channel = "stable"
	}
	var rel OTARelease
	err := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, version, channel, notes, size_bytes, sha256, download_url, published_at, active
		 FROM ota_releases WHERE channel = ? AND active = TRUE ORDER BY id DESC LIMIT 1`),
		channel).Scan(&rel.ID, &rel.Version, &rel.Channel, &rel.Notes, &rel.SizeBytes,
		&rel.SHA256, &rel.DownloadURL, &rel.PublishedAt, &rel.Active)
	if err == sql.ErrNoRows {
		return OTARelease{}, ErrNotFound
	}
	return rel, err
}
