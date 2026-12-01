package api

import (
	"context"
	"net/http"
	"strings"

	"mogo-cloud/internal/security"
	"mogo-cloud/internal/store"
)

func (s *Server) handlePairRequest(w http.ResponseWriter, r *http.Request) {
	var req struct {
		DeviceUID string `json:"device_uid"`
	}
	if err := readJSON(r, &req, 1024); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	uid := strings.TrimSpace(req.DeviceUID)
	if len(uid) < 6 || len(uid) > 64 {
		writeError(w, http.StatusBadRequest, "invalid_device_uid", "设备标识无效")
		return
	}

	deviceSecret, err := security.RandomHex(24)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成配对凭证失败")
		return
	}
	now := s.nowFn().Unix()
	var code string
	for attempt := 0; attempt < 5; attempt++ {
		c, err := security.RandomDigits(6)
		if err != nil {
			continue
		}
		err = s.store.CreatePairingCode(r.Context(), c, uid, security.SHA256Hex(deviceSecret), now, now+600)
		if err == store.ErrConflict {
			continue
		}
		if err == store.ErrRateLimited {
			writeError(w, http.StatusTooManyRequests, "rate_limited", "请求绑定码过于频繁")
			return
		}
		if err != nil {
			writeError(w, http.StatusInternalServerError, "internal_error", "创建绑定码失败")
			return
		}
		code = c
		break
	}
	if code == "" {
		writeError(w, http.StatusInternalServerError, "internal_error", "分配绑定码失败，请重试")
		return
	}

	writeJSON(w, http.StatusOK, map[string]any{
		"ok":            true,
		"code":          code,
		"device_secret": deviceSecret,
		"expires_in":    600,
		"poll_interval": 3,
	})
}

func (s *Server) handlePairConfirm(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Code       string `json:"code"`
		DeviceName string `json:"device_name"`
	}
	if err := readJSON(r, &req, 1024); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	code := strings.TrimSpace(req.Code)
	if len(code) != 6 {
		writeError(w, http.StatusBadRequest, "invalid_code", "请输入 6 位绑定码")
		return
	}
	user := currentUser(r)
	err := s.store.ConfirmPairingCode(r.Context(), code, user.ID, req.DeviceName, s.nowFn().Unix())
	switch err {
	case nil:
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	case store.ErrDeviceLimit:
		writeError(w, http.StatusForbidden, "device_limit", "已达到账号最大绑定设备数")
	case store.ErrInvalidCode:
		writeError(w, http.StatusBadRequest, "invalid_code", "绑定码无效、已使用或已过期")
	case store.ErrAccountDisabled:
		writeError(w, http.StatusForbidden, "account_disabled", "账号不可用")
	default:
		writeError(w, http.StatusInternalServerError, "internal_error", "确认绑定失败")
	}
}

func (s *Server) handlePairPoll(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Code         string `json:"code"`
		DeviceUID    string `json:"device_uid"`
		DeviceSecret string `json:"device_secret"`
	}
	if err := readJSON(r, &req, 2048); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	code := strings.TrimSpace(req.Code)
	uid := strings.TrimSpace(req.DeviceUID)
	if len(code) != 6 || uid == "" || strings.TrimSpace(req.DeviceSecret) == "" {
		writeError(w, http.StatusBadRequest, "bad_request", "参数缺失")
		return
	}

	accessTok, err := security.RandomHex(32)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成设备令牌失败")
		return
	}
	refreshTok, err := security.RandomHex(32)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成设备刷新令牌失败")
		return
	}
	bleSecret, err := security.RandomHex(32) // 64 hex chars = 32 raw bytes for HMAC-SHA256
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成 BLE 密钥失败")
		return
	}

	dev, user, status, err := s.store.ClaimPairingCode(
		r.Context(), code, uid,
		security.SHA256Hex(strings.TrimSpace(req.DeviceSecret)),
		security.SHA256Hex(accessTok),
		security.SHA256Hex(refreshTok),
		bleSecret,
		s.nowFn().Unix(),
	)
	if err != nil {
		writeError(w, http.StatusBadRequest, "invalid_pairing", "配对码无效或已过期")
		return
	}
	if status == "pending" {
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "status": "pending"})
		return
	}

	hintTarget := user.Email
	if hintTarget == "" {
		hintTarget = user.Phone
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":            true,
		"status":        "bound",
		"device_id":     dev.ID,
		"device_name":   dev.DeviceName,
		"access_token":  accessTok,
		"refresh_token": refreshTok,
		"ble_secret":    bleSecret,
		"account_hint":  security.MaskTarget(hintTarget),
	})
}

func (s *Server) handleDeviceTokenRefresh(w http.ResponseWriter, r *http.Request) {
	var req struct {
		RefreshToken string `json:"refresh_token"`
	}
	if err := readJSON(r, &req, 1024); err != nil || strings.TrimSpace(req.RefreshToken) == "" {
		writeError(w, http.StatusBadRequest, "bad_request", "缺少 refresh_token")
		return
	}
	newAccess, err := security.RandomHex(32)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成令牌失败")
		return
	}
	newRefresh, err := security.RandomHex(32)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成刷新令牌失败")
		return
	}
	dev, err := s.store.RotateDeviceTokens(
		r.Context(),
		security.SHA256Hex(strings.TrimSpace(req.RefreshToken)),
		security.SHA256Hex(newAccess),
		security.SHA256Hex(newRefresh),
		s.nowFn().Unix(),
	)
	if err == store.ErrTokenReused {
		writeError(w, http.StatusUnauthorized, "reauth_required", "设备刷新令牌已失效，请重新绑定")
		return
	}
	if err != nil {
		writeError(w, http.StatusUnauthorized, "device_unauthorized", "设备认证失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":            true,
		"device_id":     dev.ID,
		"access_token":  newAccess,
		"refresh_token": newRefresh,
	})
}

func (s *Server) handleListDevices(w http.ResponseWriter, r *http.Request) {
	user := currentUser(r)
	devs, err := s.store.ListUserDevices(r.Context(), user.ID)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "查询设备列表失败")
		return
	}
	if devs == nil {
		devs = []store.Device{}
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "devices": devs})
}

func (s *Server) handleRenameDevice(w http.ResponseWriter, r *http.Request) {
	id, ok := parsePathID(r, "id")
	if !ok {
		writeError(w, http.StatusBadRequest, "bad_request", "无效设备 ID")
		return
	}
	var req struct {
		DeviceName string `json:"device_name"`
	}
	if err := readJSON(r, &req, 1024); err != nil || strings.TrimSpace(req.DeviceName) == "" {
		writeError(w, http.StatusBadRequest, "bad_request", "设备名称不能为空")
		return
	}
	user := currentUser(r)
	dev, err := s.store.RenameUserDevice(r.Context(), user.ID, id, req.DeviceName)
	if err == store.ErrNotFound {
		writeError(w, http.StatusNotFound, "not_found", "设备不存在")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "重命名失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "device": dev})
}

func (s *Server) handleUnbindDevice(w http.ResponseWriter, r *http.Request) {
	id, ok := parsePathID(r, "id")
	if !ok {
		writeError(w, http.StatusBadRequest, "bad_request", "无效设备 ID")
		return
	}
	user := currentUser(r)
	keys, err := s.store.UnbindUserDevice(r.Context(), user.ID, id)
	if err == store.ErrNotFound {
		writeError(w, http.StatusNotFound, "not_found", "设备不存在")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "解绑失败")
		return
	}
	if len(keys) > 0 {
		go func() {
			for _, k := range keys {
				_ = s.storage.DeleteObject(context.Background(), k)
			}
		}()
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true})
}

func (s *Server) handleGetBLESecret(w http.ResponseWriter, r *http.Request) {
	id, ok := parsePathID(r, "id")
	if !ok {
		writeError(w, http.StatusBadRequest, "bad_request", "无效设备 ID")
		return
	}
	user := currentUser(r)
	dev, err := s.store.GetDeviceByID(r.Context(), id)
	if err != nil || dev.UserID != user.ID {
		writeError(w, http.StatusNotFound, "not_found", "设备不存在")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":         true,
		"device_id":  dev.ID,
		"device_uid": dev.DeviceUID,
		"ble_secret": dev.BLESecret,
	})
}
