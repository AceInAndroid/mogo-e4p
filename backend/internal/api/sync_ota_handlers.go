package api

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"path/filepath"
	"strings"

	"mogo-cloud/internal/security"
	"mogo-cloud/internal/store"
)

func isHex64(s string) bool {
	if len(s) != 64 {
		return false
	}
	for i := 0; i < 64; i++ {
		c := s[i]
		if !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
			return false
		}
	}
	return true
}

func validSyncKindAndExt(kind, filename string) (int64, bool) {
	base := filepath.Base(strings.TrimSpace(filename))
	if base == "" || base != filename || strings.Contains(base, "..") || strings.HasPrefix(base, ".") || len(base) >= 120 {
		return 0, false
	}
	ext := strings.ToLower(filepath.Ext(base))
	switch kind {
	case "standby_wallpaper", "shutdown_wallpaper", "lock_cover", "reader_bg":
		if ext != ".jpg" && ext != ".jpeg" && ext != ".png" {
			return 0, false
		}
		return 2 * 1024 * 1024, true
	case "ota_firmware":
		if ext != ".bin" {
			return 0, false
		}
		return 5 * 1024 * 1024, true
	default:
		return 0, false
	}
}

func (s *Server) handleSyncPresign(w http.ResponseWriter, r *http.Request) {
	if s.storage == nil || !s.storage.Enabled() {
		writeError(w, http.StatusServiceUnavailable, "storage_unavailable", "对象存储未配置")
		return
	}
	var req struct {
		DeviceID    int64  `json:"device_id"`
		Kind        string `json:"kind"`
		Filename    string `json:"filename"`
		SizeBytes   int64  `json:"size"`
		SHA256      string `json:"sha256"`
		ContentType string `json:"content_type"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	maxSize, ok := validSyncKindAndExt(req.Kind, req.Filename)
	if !ok || req.SizeBytes <= 0 || req.SizeBytes > maxSize || !isHex64(req.SHA256) {
		writeError(w, http.StatusBadRequest, "invalid_payload", "文件类型、大小或 SHA-256 不合法")
		return
	}

	user := currentUser(r)
	if _, err := s.store.CheckUserQuotaAndDevice(r.Context(), user.ID, req.DeviceID, req.SizeBytes); err != nil {
		if err == store.ErrQuotaExceeded {
			writeError(w, http.StatusPaymentRequired, "quota_exceeded", "云同步临时配额不足，请等待设备同步或清理旧任务")
			return
		}
		writeError(w, http.StatusNotFound, "device_not_found", "目标设备未绑定")
		return
	}

	randID, err := security.RandomHex(12)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成对象键失败")
		return
	}
	objectKey := fmt.Sprintf("sync/%d/%d/%s_%s", user.ID, req.DeviceID, randID, req.Filename)
	ct := strings.TrimSpace(req.ContentType)
	if ct == "" {
		ct = "application/octet-stream"
	}
	uploadURL, err := s.storage.PresignPut(objectKey, ct, req.SizeBytes, s.cfg.PresignPutTTL)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "presign_failed", "生成直传地址失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":         true,
		"object_key": objectKey,
		"upload_url": uploadURL,
		"expires_in": int64(s.cfg.PresignPutTTL.Seconds()),
	})
}

func (s *Server) handleCreateSyncTask(w http.ResponseWriter, r *http.Request) {
	var req struct {
		DeviceID         int64          `json:"device_id"`
		Kind             string         `json:"kind"`
		ObjectKey        string         `json:"object_key"`
		Filename         string         `json:"filename"`
		SizeBytes        int64          `json:"size"`
		SHA256           string         `json:"sha256"`
		ApplyImmediately *bool          `json:"apply_immediately"`
		Params           map[string]any `json:"params"`
	}
	if err := readJSON(r, &req, 8192); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	maxSize, ok := validSyncKindAndExt(req.Kind, req.Filename)
	if !ok || req.SizeBytes <= 0 || req.SizeBytes > maxSize || !isHex64(req.SHA256) {
		writeError(w, http.StatusBadRequest, "invalid_payload", "同步任务参数不合法")
		return
	}

	user := currentUser(r)
	expectedPrefix := fmt.Sprintf("sync/%d/%d/", user.ID, req.DeviceID)
	if req.Kind != "ota_firmware" && !strings.HasPrefix(req.ObjectKey, expectedPrefix) {
		writeError(w, http.StatusBadRequest, "invalid_object_key", "对象键不属于当前用户或设备")
		return
	}

	applyNow := true
	if req.ApplyImmediately != nil {
		applyNow = *req.ApplyImmediately
	}
	paramsBytes := []byte("{}")
	if req.Params != nil {
		if b, err := json.Marshal(req.Params); err == nil && len(b) <= 2048 {
			paramsBytes = b
		}
	}
	taskRand, err := security.RandomHex(10)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成任务号失败")
		return
	}
	now := s.nowFn()
	task, err := s.store.CreateSyncTask(r.Context(), store.SyncTask{
		ID:         "tsk_" + taskRand,
		UserID:     user.ID,
		DeviceID:   req.DeviceID,
		Kind:       req.Kind,
		ObjectKey:  req.ObjectKey,
		Filename:   req.Filename,
		SizeBytes:  req.SizeBytes,
		SHA256:     strings.ToLower(req.SHA256),
		ApplyNow:   applyNow,
		ParamsJSON: string(paramsBytes),
		CreatedAt:  now.Unix(),
		ExpiresAt:  now.Add(s.cfg.TaskTTL).Unix(),
	})
	switch err {
	case nil:
		writeJSON(w, http.StatusCreated, map[string]any{"ok": true, "task": task})
	case store.ErrQuotaExceeded:
		writeError(w, http.StatusPaymentRequired, "quota_exceeded", "云同步临时配额不足")
	case store.ErrNotFound:
		writeError(w, http.StatusNotFound, "device_not_found", "目标设备未绑定")
	default:
		writeError(w, http.StatusInternalServerError, "internal_error", "创建同步任务失败")
	}
}

func (s *Server) handleListSyncTasks(w http.ResponseWriter, r *http.Request) {
	user := currentUser(r)
	var deviceID int64
	if raw := r.URL.Query().Get("device_id"); raw != "" {
		_, _ = fmt.Sscanf(raw, "%d", &deviceID)
	}
	tasks, err := s.store.ListUserSyncTasks(r.Context(), user.ID, deviceID, 30)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "查询任务失败")
		return
	}
	if tasks == nil {
		tasks = []store.SyncTask{}
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "tasks": tasks})
}

func (s *Server) handleCancelSyncTask(w http.ResponseWriter, r *http.Request) {
	taskID := r.PathValue("id")
	if taskID == "" {
		writeError(w, http.StatusBadRequest, "bad_request", "缺少任务 ID")
		return
	}
	user := currentUser(r)
	key, err := s.store.CancelSyncTask(r.Context(), user.ID, taskID)
	if err == store.ErrNotFound {
		writeError(w, http.StatusNotFound, "not_found", "任务不存在")
		return
	}
	if err == store.ErrConflict {
		writeError(w, http.StatusConflict, "not_pending", "只能取消待同步任务")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "取消失败")
		return
	}
	if key != "" {
		go func() {
			_ = s.storage.DeleteObject(context.Background(), key)
		}()
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true})
}

func (s *Server) handleDeviceSyncPoll(w http.ResponseWriter, r *http.Request) {
	dev := currentDevice(r)
	now := s.nowFn().Unix()
	fw := strings.TrimSpace(r.URL.Query().Get("fw"))
	_ = s.store.TouchDevice(r.Context(), dev.ID, fw, now)

	tasks, err := s.store.ListDeviceSyncTasks(r.Context(), dev.ID, "pending", now, 16)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "拉取同步任务失败")
		return
	}

	type pollItem struct {
		TaskID           string          `json:"task_id"`
		Kind             string          `json:"kind"`
		Filename         string          `json:"filename"`
		Size             int64           `json:"size"`
		SHA256           string          `json:"sha256"`
		ApplyImmediately bool            `json:"apply_immediately"`
		Params           json.RawMessage `json:"params"`
		DownloadURL      string          `json:"download_url"`
	}
	items := make([]pollItem, 0, len(tasks))
	for _, t := range tasks {
		dlURL := ""
		if strings.HasPrefix(t.ObjectKey, "https://") {
			dlURL = t.ObjectKey
		} else if s.storage != nil && s.storage.Enabled() {
			u, err := s.storage.PresignGet(t.ObjectKey, s.cfg.PresignGetTTL)
			if err != nil {
				continue
			}
			dlURL = u
		}
		params := json.RawMessage("{}")
		if json.Valid([]byte(t.ParamsJSON)) {
			params = json.RawMessage(t.ParamsJSON)
		}
		items = append(items, pollItem{
			TaskID:           t.ID,
			Kind:             t.Kind,
			Filename:         t.Filename,
			Size:             t.SizeBytes,
			SHA256:           t.SHA256,
			ApplyImmediately: t.ApplyNow,
			Params:           params,
			DownloadURL:      dlURL,
		})
	}
	writeJSON(w, http.StatusOK, map[string]any{"items": items})
}

func (s *Server) handleDeviceSyncAck(w http.ResponseWriter, r *http.Request) {
	var req struct {
		TaskID string `json:"task_id"`
		Status string `json:"status"` // acked | failed
	}
	if err := readJSON(r, &req, 1024); err != nil || strings.TrimSpace(req.TaskID) == "" {
		writeError(w, http.StatusBadRequest, "bad_request", "缺少 task_id")
		return
	}
	dev := currentDevice(r)
	key, err := s.store.AckSyncTask(r.Context(), dev.ID, strings.TrimSpace(req.TaskID), req.Status, s.nowFn().Unix())
	if err == store.ErrNotFound {
		writeError(w, http.StatusNotFound, "not_found", "任务不存在")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "确认失败")
		return
	}
	if key != "" && !strings.HasPrefix(key, "https://") {
		go func() {
			_ = s.storage.DeleteObject(context.Background(), key)
		}()
	}
	w.WriteHeader(http.StatusNoContent)
}

func (s *Server) handleLatestOTA(w http.ResponseWriter, r *http.Request) {
	channel := strings.TrimSpace(r.URL.Query().Get("channel"))
	if channel == "" {
		channel = "stable"
	}
	rel, err := s.store.GetLatestOTARelease(r.Context(), channel)
	if err == nil {
		writeJSON(w, http.StatusOK, map[string]any{
			"ok":           true,
			"version":      rel.Version,
			"channel":      rel.Channel,
			"notes":        rel.Notes,
			"size":         rel.SizeBytes,
			"sha256":       rel.SHA256,
			"download_url": rel.DownloadURL,
			"published_at": rel.PublishedAt,
		})
		return
	}
	if s.cfg.DefaultOTAVersion != "" && s.cfg.DefaultOTAURL != "" {
		writeJSON(w, http.StatusOK, map[string]any{
			"ok":           true,
			"version":      s.cfg.DefaultOTAVersion,
			"channel":      channel,
			"notes":        s.cfg.DefaultOTANotes,
			"size":         s.cfg.DefaultOTASize,
			"sha256":       s.cfg.DefaultOTASHA256,
			"download_url": s.cfg.DefaultOTAURL,
		})
		return
	}
	writeError(w, http.StatusNotFound, "no_release", "暂无可用固件版本")
}
