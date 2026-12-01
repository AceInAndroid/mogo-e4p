package api

import (
	"context"
	"net/http"
	"strings"

	"mogo-cloud/internal/security"
	"mogo-cloud/internal/store"
)

type ctxKey int

const (
	ctxUserKey ctxKey = iota + 1
	ctxDeviceKey
)

func bearerToken(r *http.Request) string {
	auth := strings.TrimSpace(r.Header.Get("Authorization"))
	if len(auth) > 7 && strings.EqualFold(auth[:7], "Bearer ") {
		return strings.TrimSpace(auth[7:])
	}
	return ""
}

func (s *Server) requireUser(next http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		tok := bearerToken(r)
		if tok == "" {
			writeError(w, http.StatusUnauthorized, "unauthorized", "请先登录")
			return
		}
		claims, err := security.VerifyJWT(s.cfg.JWTSecret, tok, s.nowFn())
		if err != nil || claims.Typ != "user" {
			writeError(w, http.StatusUnauthorized, "invalid_token", "登录已过期，请重新登录")
			return
		}
		user, err := s.store.GetUserByID(r.Context(), claims.Sub)
		if err != nil {
			writeError(w, http.StatusUnauthorized, "unauthorized", "用户不存在或已注销")
			return
		}
		if user.Status != "active" {
			writeError(w, http.StatusForbidden, "account_disabled", "账号已被停用")
			return
		}
		ctx := context.WithValue(r.Context(), ctxUserKey, user)
		next(w, r.WithContext(ctx))
	}
}

func (s *Server) requireAdmin(next http.HandlerFunc) http.HandlerFunc {
	return s.requireUser(func(w http.ResponseWriter, r *http.Request) {
		user := currentUser(r)
		if user.Role != "admin" {
			writeError(w, http.StatusForbidden, "forbidden", "需要管理员权限")
			return
		}
		next(w, r)
	})
}

func (s *Server) requireDevice(next http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		tok := bearerToken(r)
		if tok == "" {
			writeError(w, http.StatusUnauthorized, "device_unauthorized", "缺少设备访问令牌")
			return
		}
		dev, err := s.store.GetDeviceByAccessTokenHash(r.Context(), security.SHA256Hex(tok))
		if err != nil || dev.UserID == 0 {
			writeError(w, http.StatusUnauthorized, "device_unauthorized", "设备未绑定或令牌失效")
			return
		}
		user, err := s.store.GetUserByID(r.Context(), dev.UserID)
		if err != nil || user.Status != "active" {
			writeError(w, http.StatusForbidden, "account_disabled", "所属账号不可用")
			return
		}
		ctx := context.WithValue(r.Context(), ctxDeviceKey, dev)
		next(w, r.WithContext(ctx))
	}
}

func currentUser(r *http.Request) store.User {
	u, _ := r.Context().Value(ctxUserKey).(store.User)
	return u
}

func currentDevice(r *http.Request) store.Device {
	d, _ := r.Context().Value(ctxDeviceKey).(store.Device)
	return d
}
