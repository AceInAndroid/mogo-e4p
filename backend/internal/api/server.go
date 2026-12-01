package api

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"strconv"
	"strings"
	"time"

	"mogo-cloud/internal/config"
	"mogo-cloud/internal/notify"
	"mogo-cloud/internal/storage"
	"mogo-cloud/internal/store"
)

type Server struct {
	cfg     config.Config
	store   *store.Store
	storage storage.ObjectStorage
	sender  notify.CodeSender
	mux     *http.ServeMux
	nowFn   func() time.Time
}

func NewServer(cfg config.Config, st *store.Store, obj storage.ObjectStorage, sender notify.CodeSender) *Server {
	s := &Server{
		cfg:     cfg,
		store:   st,
		storage: obj,
		sender:  sender,
		mux:     http.NewServeMux(),
		nowFn:   func() time.Time { return time.Now().UTC() },
	}
	s.registerRoutes()
	return s
}

func (s *Server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Header().Set("Access-Control-Allow-Origin", "*")
	w.Header().Set("Access-Control-Allow-Headers", "Authorization, Content-Type")
	w.Header().Set("Access-Control-Allow-Methods", "GET, POST, PATCH, DELETE, OPTIONS")
	if r.Method == http.MethodOptions {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	s.mux.ServeHTTP(w, r)
}

func (s *Server) StartSweeper(ctx context.Context) {
	ticker := time.NewTicker(10 * time.Minute)
	go func() {
		defer ticker.Stop()
		for {
			select {
			case <-ctx.Done():
				return
			case <-ticker.C:
				s.SweepOnce(ctx)
			}
		}
	}()
}

func (s *Server) SweepOnce(ctx context.Context) {
	now := s.nowFn().Unix()
	s.store.ExpireOldCodes(ctx, now)
	keys, err := s.store.SweepExpiredSyncTasks(ctx, now)
	if err != nil {
		log.Printf("sweep expired tasks error: %v", err)
		return
	}
	for _, k := range keys {
		if err := s.storage.DeleteObject(ctx, k); err != nil {
			log.Printf("sweep delete object %s error: %v", k, err)
		}
	}
}

func (s *Server) registerRoutes() {
	s.mux.HandleFunc("GET /healthz", s.handleHealth)

	// Auth
	s.mux.HandleFunc("POST /api/v1/auth/send-code", s.handleSendCode)
	s.mux.HandleFunc("POST /api/v1/auth/register", s.handleRegister)
	s.mux.HandleFunc("POST /api/v1/auth/login", s.handleLogin)
	s.mux.HandleFunc("POST /api/v1/auth/refresh", s.handleRefresh)
	s.mux.HandleFunc("POST /api/v1/auth/logout", s.handleLogout)
	s.mux.HandleFunc("POST /api/v1/auth/reset-password", s.handleResetPassword)

	// Current User Profile
	s.mux.HandleFunc("GET /api/v1/users/me", s.requireUser(s.handleGetMe))
	s.mux.HandleFunc("PATCH /api/v1/users/me", s.requireUser(s.handleUpdateMe))
	s.mux.HandleFunc("POST /api/v1/users/me/password", s.requireUser(s.handleChangePassword))
	s.mux.HandleFunc("DELETE /api/v1/users/me", s.requireUser(s.handleDeleteMe))

	// Admin User & OTA Management
	s.mux.HandleFunc("GET /api/v1/admin/stats", s.requireAdmin(s.handleAdminStats))
	s.mux.HandleFunc("GET /api/v1/admin/users", s.requireAdmin(s.handleAdminListUsers))
	s.mux.HandleFunc("GET /api/v1/admin/users/{id}", s.requireAdmin(s.handleAdminGetUser))
	s.mux.HandleFunc("PATCH /api/v1/admin/users/{id}", s.requireAdmin(s.handleAdminUpdateUser))
	s.mux.HandleFunc("POST /api/v1/admin/ota", s.requireAdmin(s.handleAdminPublishOTA))

	// Device Pairing & Management
	s.mux.HandleFunc("POST /api/v1/device/pair/request", s.handlePairRequest)
	s.mux.HandleFunc("POST /api/v1/device/pair/confirm", s.requireUser(s.handlePairConfirm))
	s.mux.HandleFunc("POST /api/v1/device/pair/poll", s.handlePairPoll)
	s.mux.HandleFunc("POST /api/v1/device/token/refresh", s.handleDeviceTokenRefresh)
	s.mux.HandleFunc("GET /api/v1/devices", s.requireUser(s.handleListDevices))
	s.mux.HandleFunc("PATCH /api/v1/devices/{id}", s.requireUser(s.handleRenameDevice))
	s.mux.HandleFunc("DELETE /api/v1/devices/{id}", s.requireUser(s.handleUnbindDevice))
	s.mux.HandleFunc("GET /api/v1/devices/{id}/ble-secret", s.requireUser(s.handleGetBLESecret))

	// Sync Control Plane & OTA
	s.mux.HandleFunc("POST /api/v1/sync/presign", s.requireUser(s.handleSyncPresign))
	s.mux.HandleFunc("POST /api/v1/sync/tasks", s.requireUser(s.handleCreateSyncTask))
	s.mux.HandleFunc("GET /api/v1/sync/tasks", s.requireUser(s.handleListSyncTasks))
	s.mux.HandleFunc("DELETE /api/v1/sync/tasks/{id}", s.requireUser(s.handleCancelSyncTask))
	s.mux.HandleFunc("GET /api/v1/sync/poll", s.requireDevice(s.handleDeviceSyncPoll))
	s.mux.HandleFunc("POST /api/v1/sync/ack", s.requireDevice(s.handleDeviceSyncAck))
	s.mux.HandleFunc("GET /api/v1/ota/latest", s.handleLatestOTA)
}

func (s *Server) handleHealth(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":         true,
		"r2_enabled": s.storage != nil && s.storage.Enabled(),
		"time":       s.nowFn().Unix(),
	})
}

func readJSON(r *http.Request, dst any, maxBytes int64) error {
	if maxBytes <= 0 {
		maxBytes = 32 * 1024
	}
	body := io.LimitReader(r.Body, maxBytes+1)
	raw, err := io.ReadAll(body)
	if err != nil {
		return err
	}
	if int64(len(raw)) > maxBytes {
		return errors.New("payload too large")
	}
	dec := json.NewDecoder(strings.NewReader(string(raw)))
	dec.DisallowUnknownFields()
	return dec.Decode(dst)
}

func writeJSON(w http.ResponseWriter, status int, payload any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(payload)
}

func writeError(w http.ResponseWriter, status int, code, msg string) {
	writeJSON(w, status, map[string]any{
		"ok":    false,
		"error": code,
		"msg":   msg,
	})
}

func parsePathID(r *http.Request, name string) (int64, bool) {
	id, err := strconv.ParseInt(r.PathValue(name), 10, 64)
	return id, err == nil && id > 0
}
