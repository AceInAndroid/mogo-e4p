package api

import (
	"net/http"
	"strconv"
	"strings"

	"mogo-cloud/internal/store"
)

func (s *Server) handleAdminStats(w http.ResponseWriter, r *http.Request) {
	users, activeUsers, devices, pendingTasks := s.store.CountUsersAndDevices(r.Context())
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":            true,
		"users":         users,
		"active_users":  activeUsers,
		"bound_devices": devices,
		"pending_tasks": pendingTasks,
	})
}

func (s *Server) handleAdminListUsers(w http.ResponseWriter, r *http.Request) {
	q := r.URL.Query()
	page, _ := strconv.Atoi(q.Get("page"))
	pageSize, _ := strconv.Atoi(q.Get("page_size"))
	if page < 1 {
		page = 1
	}
	if pageSize < 1 || pageSize > 100 {
		pageSize = 20
	}
	list, total, err := s.store.ListUsers(r.Context(), q.Get("q"), q.Get("status"), page, pageSize)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "查询用户列表失败")
		return
	}
	if list == nil {
		list = []store.User{}
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":        true,
		"users":     list,
		"total":     total,
		"page":      page,
		"page_size": pageSize,
	})
}

func (s *Server) handleAdminGetUser(w http.ResponseWriter, r *http.Request) {
	id, ok := parsePathID(r, "id")
	if !ok {
		writeError(w, http.StatusBadRequest, "bad_request", "无效用户 ID")
		return
	}
	u, err := s.store.GetUserByID(r.Context(), id)
	if err == store.ErrNotFound {
		writeError(w, http.StatusNotFound, "not_found", "用户不存在")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "查询失败")
		return
	}
	devs, _ := s.store.ListUserDevices(r.Context(), id)
	if devs == nil {
		devs = []store.Device{}
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":      true,
		"user":    u,
		"devices": devs,
	})
}

func (s *Server) handleAdminUpdateUser(w http.ResponseWriter, r *http.Request) {
	id, ok := parsePathID(r, "id")
	if !ok {
		writeError(w, http.StatusBadRequest, "bad_request", "无效用户 ID")
		return
	}
	var req struct {
		Status     *string `json:"status"`
		Role       *string `json:"role"`
		QuotaBytes *int64  `json:"quota_bytes"`
		MaxDevices *int    `json:"max_devices"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	if req.Status != nil && *req.Status != "active" && *req.Status != "disabled" {
		writeError(w, http.StatusBadRequest, "invalid_status", "状态仅支持 active 或 disabled")
		return
	}
	if req.Role != nil && *req.Role != "user" && *req.Role != "admin" {
		writeError(w, http.StatusBadRequest, "invalid_role", "角色仅支持 user 或 admin")
		return
	}

	me := currentUser(r)
	if me.ID == id && req.Status != nil && *req.Status == "disabled" {
		writeError(w, http.StatusBadRequest, "cannot_disable_self", "不能停用当前登录管理员")
		return
	}

	updated, err := s.store.AdminUpdateUser(r.Context(), id, req.Status, req.Role, req.QuotaBytes, req.MaxDevices, s.nowFn().Unix())
	if err == store.ErrNotFound {
		writeError(w, http.StatusNotFound, "not_found", "用户不存在")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "更新用户失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "user": updated})
}

func (s *Server) handleAdminPublishOTA(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Version     string `json:"version"`
		Channel     string `json:"channel"`
		Notes       string `json:"notes"`
		SizeBytes   int64  `json:"size"`
		SHA256      string `json:"sha256"`
		DownloadURL string `json:"download_url"`
	}
	if err := readJSON(r, &req, 8192); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	req.Version = strings.TrimSpace(req.Version)
	req.Channel = strings.TrimSpace(req.Channel)
	if req.Channel == "" {
		req.Channel = "stable"
	}
	if req.Version == "" || !isHex64(req.SHA256) || req.SizeBytes <= 0 || !strings.HasPrefix(req.DownloadURL, "https://") {
		writeError(w, http.StatusBadRequest, "invalid_ota", "请提供合法版本号、HTTPS 下载地址、大小和 SHA-256")
		return
	}
	rel, err := s.store.PublishOTARelease(r.Context(), store.OTARelease{
		Version:     req.Version,
		Channel:     req.Channel,
		Notes:       req.Notes,
		SizeBytes:   req.SizeBytes,
		SHA256:      strings.ToLower(req.SHA256),
		DownloadURL: req.DownloadURL,
		PublishedAt: s.nowFn().Unix(),
	})
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "发布 OTA 清单失败")
		return
	}
	writeJSON(w, http.StatusCreated, map[string]any{"ok": true, "release": rel})
}
