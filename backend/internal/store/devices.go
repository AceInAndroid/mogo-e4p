package store

import (
	"context"
	"database/sql"
	"strings"
)

func (s *Store) CreatePairingCode(ctx context.Context, code, deviceUID, secretHash string, now, expiresAt int64) error {
	var recent int
	if err := s.db.QueryRowContext(ctx, s.q(
		`SELECT COUNT(*) FROM pairing_codes WHERE device_uid = ? AND created_at > ?`),
		deviceUID, now-10).Scan(&recent); err != nil {
		return err
	}
	if recent >= 3 {
		return ErrRateLimited
	}
	_, _ = s.db.ExecContext(ctx, s.q(`DELETE FROM pairing_codes WHERE device_uid = ? AND status = 'pending'`), deviceUID)
	_, err := s.db.ExecContext(ctx, s.q(
		`INSERT INTO pairing_codes (code, device_uid, device_secret, user_id, device_name, status, expires_at, created_at)
		 VALUES (?, ?, ?, 0, '', 'pending', ?, ?)`),
		code, deviceUID, secretHash, expiresAt, now)
	if err != nil && isUniqueErr(err) {
		return ErrConflict
	}
	return err
}

func (s *Store) ConfirmPairingCode(ctx context.Context, code string, userID int64, deviceName string, now int64) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()

	var p PairingCode
	err = tx.QueryRowContext(ctx, s.q(
		`SELECT code, device_uid, status, expires_at FROM pairing_codes WHERE code = ?`),
		code).Scan(&p.Code, &p.DeviceUID, &p.Status, &p.ExpiresAt)
	if err == sql.ErrNoRows {
		return ErrInvalidCode
	}
	if err != nil {
		return err
	}
	if p.Status != "pending" || now > p.ExpiresAt {
		return ErrInvalidCode
	}

	var maxDevices, currentDevices int
	if err := tx.QueryRowContext(ctx, s.q(`SELECT max_devices FROM users WHERE id = ? AND status = 'active'`), userID).Scan(&maxDevices); err != nil {
		if err == sql.ErrNoRows {
			return ErrAccountDisabled
		}
		return err
	}
	if err := tx.QueryRowContext(ctx, s.q(`SELECT COUNT(*) FROM devices WHERE user_id = ? AND device_uid != ?`), userID, p.DeviceUID).Scan(&currentDevices); err != nil {
		return err
	}
	if currentDevices >= maxDevices {
		return ErrDeviceLimit
	}

	name := strings.TrimSpace(deviceName)
	if name == "" {
		name = "mogo E-INK4 Plus"
	}
	res, err := tx.ExecContext(ctx, s.q(
		`UPDATE pairing_codes SET user_id = ?, device_name = ?, status = 'confirmed'
		 WHERE code = ? AND status = 'pending'`),
		userID, name, code)
	if err != nil {
		return err
	}
	n, _ := res.RowsAffected()
	if n == 0 {
		return ErrInvalidCode
	}
	return tx.Commit()
}

// ClaimPairingCode is polled by the e-ink reader. It transitions confirmed -> claimed atomically.
func (s *Store) ClaimPairingCode(ctx context.Context, code, deviceUID, secretHash, tokenHash, refreshHash, bleSecret string, now int64) (Device, User, string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Device{}, User{}, "", err
	}
	defer tx.Rollback()

	var p PairingCode
	err = tx.QueryRowContext(ctx, s.q(
		`SELECT code, device_uid, device_secret, user_id, device_name, status, expires_at
		 FROM pairing_codes WHERE code = ?`),
		code).Scan(&p.Code, &p.DeviceUID, &p.DeviceSecret, &p.UserID, &p.DeviceName, &p.Status, &p.ExpiresAt)
	if err == sql.ErrNoRows {
		return Device{}, User{}, "", ErrInvalidCode
	}
	if err != nil {
		return Device{}, User{}, "", err
	}
	if p.DeviceUID != deviceUID || p.DeviceSecret != secretHash || now > p.ExpiresAt {
		return Device{}, User{}, "", ErrInvalidCode
	}
	if p.Status == "pending" {
		return Device{}, User{}, "pending", nil
	}
	if p.Status != "confirmed" {
		return Device{}, User{}, "", ErrInvalidCode
	}

	res, err := tx.ExecContext(ctx, s.q(
		`UPDATE pairing_codes SET status = 'claimed' WHERE code = ? AND status = 'confirmed'`), code)
	if err != nil {
		return Device{}, User{}, "", err
	}
	rows, _ := res.RowsAffected()
	if rows == 0 {
		return Device{}, User{}, "", ErrInvalidCode
	}

	var existingID int64
	err = tx.QueryRowContext(ctx, s.q(`SELECT id FROM devices WHERE device_uid = ?`), deviceUID).Scan(&existingID)
	if err == sql.ErrNoRows {
		existingID, err = s.insertReturningID(ctx, tx,
			`INSERT INTO devices (device_uid, user_id, device_name, fw_version, token_hash, refresh_hash, ble_secret, last_seen_at, bound_at)
			 VALUES (?, ?, ?, '', ?, ?, ?, ?, ?)`,
			deviceUID, p.UserID, p.DeviceName, tokenHash, refreshHash, bleSecret, now, now)
		if err != nil {
			return Device{}, User{}, "", err
		}
	} else if err == nil {
		if _, err := tx.ExecContext(ctx, s.q(
			`UPDATE devices SET user_id = ?, device_name = ?, token_hash = ?, refresh_hash = ?, ble_secret = ?, last_seen_at = ?, bound_at = ?
			 WHERE id = ?`),
			p.UserID, p.DeviceName, tokenHash, refreshHash, bleSecret, now, now, existingID); err != nil {
			return Device{}, User{}, "", err
		}
	} else {
		return Device{}, User{}, "", err
	}

	if err := tx.Commit(); err != nil {
		return Device{}, User{}, "", err
	}
	dev, err := s.GetDeviceByID(ctx, existingID)
	if err != nil {
		return Device{}, User{}, "", err
	}
	user, err := s.GetUserByID(ctx, p.UserID)
	if err != nil {
		return Device{}, User{}, "", err
	}
	return dev, user, "claimed", nil
}

func scanDevice(row interface{ Scan(...any) error }) (Device, error) {
	var d Device
	var uid sql.NullInt64
	err := row.Scan(&d.ID, &d.DeviceUID, &uid, &d.DeviceName, &d.FWVersion,
		&d.TokenHash, &d.RefreshHash, &d.BLESecret, &d.LastSeenAt, &d.BoundAt)
	if err != nil {
		return d, err
	}
	if uid.Valid {
		d.UserID = uid.Int64
	}
	return d, nil
}

func (s *Store) GetDeviceByID(ctx context.Context, id int64) (Device, error) {
	row := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, device_uid, user_id, device_name, fw_version, token_hash, refresh_hash, ble_secret, last_seen_at, bound_at
		 FROM devices WHERE id = ?`), id)
	d, err := scanDevice(row)
	if err == sql.ErrNoRows {
		return d, ErrNotFound
	}
	return d, err
}

func (s *Store) GetDeviceByAccessTokenHash(ctx context.Context, tokenHash string) (Device, error) {
	if tokenHash == "" {
		return Device{}, ErrNotFound
	}
	row := s.db.QueryRowContext(ctx, s.q(
		`SELECT id, device_uid, user_id, device_name, fw_version, token_hash, refresh_hash, ble_secret, last_seen_at, bound_at
		 FROM devices WHERE token_hash = ? AND user_id IS NOT NULL`), tokenHash)
	d, err := scanDevice(row)
	if err == sql.ErrNoRows {
		return d, ErrNotFound
	}
	return d, err
}

func (s *Store) RotateDeviceTokens(ctx context.Context, oldRefreshHash, newTokenHash, newRefreshHash string, now int64) (Device, error) {
	if oldRefreshHash == "" {
		return Device{}, ErrNotFound
	}
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return Device{}, err
	}
	defer tx.Rollback()

	row := tx.QueryRowContext(ctx, s.q(
		`SELECT id, device_uid, user_id, device_name, fw_version, token_hash, refresh_hash, ble_secret, last_seen_at, bound_at
		 FROM devices WHERE refresh_hash = ? AND user_id IS NOT NULL`), oldRefreshHash)
	d, err := scanDevice(row)
	if err == sql.ErrNoRows {
		return Device{}, ErrTokenReused
	}
	if err != nil {
		return Device{}, err
	}
	res, err := tx.ExecContext(ctx, s.q(
		`UPDATE devices SET token_hash = ?, refresh_hash = ?, last_seen_at = ? WHERE id = ? AND refresh_hash = ?`),
		newTokenHash, newRefreshHash, now, d.ID, oldRefreshHash)
	if err != nil {
		return Device{}, err
	}
	n, _ := res.RowsAffected()
	if n == 0 {
		return Device{}, ErrTokenReused
	}
	if err := tx.Commit(); err != nil {
		return Device{}, err
	}
	return s.GetDeviceByID(ctx, d.ID)
}

func (s *Store) TouchDevice(ctx context.Context, deviceID int64, fwVersion string, now int64) error {
	if strings.TrimSpace(fwVersion) != "" {
		_, err := s.db.ExecContext(ctx, s.q(`UPDATE devices SET last_seen_at = ?, fw_version = ? WHERE id = ?`), now, strings.TrimSpace(fwVersion), deviceID)
		return err
	}
	_, err := s.db.ExecContext(ctx, s.q(`UPDATE devices SET last_seen_at = ? WHERE id = ?`), now, deviceID)
	return err
}

func (s *Store) ListUserDevices(ctx context.Context, userID int64) ([]Device, error) {
	rows, err := s.db.QueryContext(ctx, s.q(
		`SELECT id, device_uid, user_id, device_name, fw_version, token_hash, refresh_hash, ble_secret, last_seen_at, bound_at
		 FROM devices WHERE user_id = ? ORDER BY bound_at DESC`), userID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []Device
	for rows.Next() {
		d, err := scanDevice(rows)
		if err != nil {
			return nil, err
		}
		out = append(out, d)
	}
	return out, rows.Err()
}

func (s *Store) RenameUserDevice(ctx context.Context, userID, deviceID int64, name string) (Device, error) {
	trimmed := strings.TrimSpace(name)
	if trimmed == "" {
		return Device{}, ErrInvalidCode
	}
	res, err := s.db.ExecContext(ctx, s.q(`UPDATE devices SET device_name = ? WHERE id = ? AND user_id = ?`), trimmed, deviceID, userID)
	if err != nil {
		return Device{}, err
	}
	n, _ := res.RowsAffected()
	if n == 0 {
		return Device{}, ErrNotFound
	}
	return s.GetDeviceByID(ctx, deviceID)
}

func (s *Store) UnbindUserDevice(ctx context.Context, userID, deviceID int64) ([]string, error) {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return nil, err
	}
	defer tx.Rollback()

	var ownerID sql.NullInt64
	err = tx.QueryRowContext(ctx, s.q(`SELECT user_id FROM devices WHERE id = ?`), deviceID).Scan(&ownerID)
	if err == sql.ErrNoRows || !ownerID.Valid || ownerID.Int64 != userID {
		return nil, ErrNotFound
	}

	rows, err := tx.QueryContext(ctx, s.q(
		`SELECT object_key, size_bytes FROM sync_tasks WHERE device_id = ? AND user_id = ? AND status = 'pending'`),
		deviceID, userID)
	if err != nil {
		return nil, err
	}
	var keys []string
	var refund int64
	for rows.Next() {
		var k string
		var sz int64
		if err := rows.Scan(&k, &sz); err == nil {
			if k != "" {
				keys = append(keys, k)
			}
			refund += sz
		}
	}
	rows.Close()

	if _, err := tx.ExecContext(ctx, s.q(`UPDATE sync_tasks SET status = 'cancelled' WHERE device_id = ? AND status = 'pending'`), deviceID); err != nil {
		return nil, err
	}
	if refund > 0 {
		_, _ = tx.ExecContext(ctx, s.q(
			`UPDATE users SET used_bytes = CASE WHEN used_bytes > ? THEN used_bytes - ? ELSE 0 END WHERE id = ?`),
			refund, refund, userID)
	}
	if _, err := tx.ExecContext(ctx, s.q(
		`UPDATE devices SET user_id = NULL, token_hash = '', refresh_hash = '', ble_secret = '' WHERE id = ?`), deviceID); err != nil {
		return nil, err
	}
	return keys, tx.Commit()
}
