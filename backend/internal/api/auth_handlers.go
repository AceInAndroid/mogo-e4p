package api

import (
	"net/http"
	"regexp"
	"strings"

	"mogo-cloud/internal/security"
	"mogo-cloud/internal/store"
)

var (
	emailRe = regexp.MustCompile(`^[^\s@]+@[^\s@]+\.[^\s@]+$`)
	phoneRe = regexp.MustCompile(`^\+?[0-9]{7,18}$`)
)

func normalizeTarget(raw string) (email, phone, norm string, ok bool) {
	t := strings.TrimSpace(raw)
	if emailRe.MatchString(t) {
		low := strings.ToLower(t)
		return low, "", low, true
	}
	if phoneRe.MatchString(t) {
		return "", t, t, true
	}
	return "", "", "", false
}

func (s *Server) handleSendCode(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Target  string `json:"target"`
		Purpose string `json:"purpose"` // register | reset_password
	}
	if err := readJSON(r, &req, 2048); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	_, _, target, ok := normalizeTarget(req.Target)
	if !ok || (req.Purpose != "register" && req.Purpose != "reset_password") {
		writeError(w, http.StatusBadRequest, "invalid_target", "请输入有效的邮箱或手机号")
		return
	}

	if req.Purpose == "register" {
		if _, err := s.store.GetUserByIdentifier(r.Context(), target); err == nil {
			writeError(w, http.StatusConflict, "already_registered", "该账号已注册")
			return
		}
	}

	code, err := security.RandomDigits(6)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成验证码失败")
		return
	}
	now := s.nowFn().Unix()
	err = s.store.SaveVerificationCode(r.Context(), target, req.Purpose, security.SHA256Hex(code), now, now+600)
	if err == store.ErrRateLimited {
		writeError(w, http.StatusTooManyRequests, "rate_limited", "请求过于频繁，请 60 秒后再试")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "保存验证码失败")
		return
	}
	if err := s.sender.SendCode(target, req.Purpose, code); err != nil {
		writeError(w, http.StatusBadGateway, "send_failed", "验证码发送失败，请检查邮箱/短信配置")
		return
	}

	resp := map[string]any{"ok": true, "expires_in": 600}
	if s.cfg.DevMode {
		resp["dev_code"] = code
	}
	writeJSON(w, http.StatusOK, resp)
}

func (s *Server) handleRegister(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Target     string `json:"target"`
		Code       string `json:"code"`
		Password   string `json:"password"`
		Nickname   string `json:"nickname"`
		ClientInfo string `json:"client_info"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	email, phone, target, ok := normalizeTarget(req.Target)
	if !ok {
		writeError(w, http.StatusBadRequest, "invalid_target", "请输入有效的邮箱或手机号")
		return
	}
	passHash, err := security.HashPassword(req.Password)
	if err != nil {
		writeError(w, http.StatusBadRequest, "weak_password", "密码长度需为 8 至 128 位")
		return
	}

	now := s.nowFn().Unix()
	if err := s.store.ConsumeVerificationCode(r.Context(), target, "register", security.SHA256Hex(strings.TrimSpace(req.Code)), now); err != nil {
		writeError(w, http.StatusBadRequest, "invalid_code", "验证码无效或已过期")
		return
	}

	role := "user"
	if first, err := s.store.IsFirstUser(r.Context()); err == nil && first {
		role = "admin"
	}
	user, err := s.store.CreateUser(r.Context(), email, phone, passHash, strings.TrimSpace(req.Nickname), role, s.cfg.DefaultQuota, s.cfg.DefaultMaxDevs, now)
	if err == store.ErrConflict {
		writeError(w, http.StatusConflict, "already_registered", "该账号已注册")
		return
	}
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "注册失败")
		return
	}

	s.issueUserTokens(w, r, user, req.ClientInfo, http.StatusCreated)
}

func (s *Server) handleLogin(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Target     string `json:"target"`
		Password   string `json:"password"`
		ClientInfo string `json:"client_info"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	user, err := s.store.GetUserByIdentifier(r.Context(), req.Target)
	if err != nil || !security.VerifyPassword(req.Password, user.PasswordHash) {
		writeError(w, http.StatusUnauthorized, "invalid_credentials", "账号或密码错误")
		return
	}
	if user.Status != "active" {
		writeError(w, http.StatusForbidden, "account_disabled", "账号已被停用")
		return
	}
	now := s.nowFn().Unix()
	_ = s.store.UpdateLastLogin(r.Context(), user.ID, now)
	user.LastLoginAt = now
	s.issueUserTokens(w, r, user, req.ClientInfo, http.StatusOK)
}

func (s *Server) handleRefresh(w http.ResponseWriter, r *http.Request) {
	var req struct {
		RefreshToken string `json:"refresh_token"`
	}
	if err := readJSON(r, &req, 2048); err != nil || strings.TrimSpace(req.RefreshToken) == "" {
		writeError(w, http.StatusBadRequest, "bad_request", "缺少 refresh_token")
		return
	}

	newRefresh, err := security.RandomHex(32)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成令牌失败")
		return
	}
	nowTime := s.nowFn()
	now := nowTime.Unix()
	user, err := s.store.RotateSession(
		r.Context(),
		security.SHA256Hex(strings.TrimSpace(req.RefreshToken)),
		security.SHA256Hex(newRefresh),
		nowTime.Add(s.cfg.RefreshTokenTTL).Unix(),
		now,
	)
	if err == store.ErrTokenReused {
		writeError(w, http.StatusUnauthorized, "token_reused", "刷新令牌已失效，请重新登录")
		return
	}
	if err == store.ErrAccountDisabled {
		writeError(w, http.StatusForbidden, "account_disabled", "账号已被停用")
		return
	}
	if err != nil {
		writeError(w, http.StatusUnauthorized, "invalid_refresh", "刷新会话失败，请重新登录")
		return
	}

	access, err := security.SignJWT(s.cfg.JWTSecret, user.ID, user.Role, "user", s.cfg.AccessTokenTTL, nowTime)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "签发令牌失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":            true,
		"access_token":  access,
		"refresh_token": newRefresh,
		"expires_in":    int64(s.cfg.AccessTokenTTL.Seconds()),
		"user":          user,
	})
}

func (s *Server) handleLogout(w http.ResponseWriter, r *http.Request) {
	var req struct {
		RefreshToken string `json:"refresh_token"`
	}
	if err := readJSON(r, &req, 2048); err == nil && strings.TrimSpace(req.RefreshToken) != "" {
		_ = s.store.RevokeSession(r.Context(), security.SHA256Hex(strings.TrimSpace(req.RefreshToken)), s.nowFn().Unix())
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true})
}

func (s *Server) handleResetPassword(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Target      string `json:"target"`
		Code        string `json:"code"`
		NewPassword string `json:"new_password"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	_, _, target, ok := normalizeTarget(req.Target)
	if !ok {
		writeError(w, http.StatusBadRequest, "invalid_target", "请输入有效的邮箱或手机号")
		return
	}
	passHash, err := security.HashPassword(req.NewPassword)
	if err != nil {
		writeError(w, http.StatusBadRequest, "weak_password", "密码长度需为 8 至 128 位")
		return
	}
	user, err := s.store.GetUserByIdentifier(r.Context(), target)
	if err != nil {
		writeError(w, http.StatusNotFound, "not_found", "账号不存在")
		return
	}
	now := s.nowFn().Unix()
	if err := s.store.ConsumeVerificationCode(r.Context(), target, "reset_password", security.SHA256Hex(strings.TrimSpace(req.Code)), now); err != nil {
		writeError(w, http.StatusBadRequest, "invalid_code", "验证码无效或已过期")
		return
	}
	if err := s.store.UpdateUserPassword(r.Context(), user.ID, passHash, now); err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "重置密码失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true})
}

func (s *Server) issueUserTokens(w http.ResponseWriter, r *http.Request, user store.User, clientInfo string, status int) {
	nowTime := s.nowFn()
	access, err := security.SignJWT(s.cfg.JWTSecret, user.ID, user.Role, "user", s.cfg.AccessTokenTTL, nowTime)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "签发令牌失败")
		return
	}
	refresh, err := security.RandomHex(32)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "生成刷新令牌失败")
		return
	}
	if err := s.store.CreateSession(
		r.Context(), user.ID, security.SHA256Hex(refresh), strings.TrimSpace(clientInfo),
		nowTime.Add(s.cfg.RefreshTokenTTL).Unix(), nowTime.Unix(),
	); err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "保存登录会话失败")
		return
	}
	writeJSON(w, status, map[string]any{
		"ok":            true,
		"access_token":  access,
		"refresh_token": refresh,
		"expires_in":    int64(s.cfg.AccessTokenTTL.Seconds()),
		"user":          user,
	})
}
