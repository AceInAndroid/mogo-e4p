package api

import (
	"context"
	"net/http"

	"mogo-cloud/internal/security"
)

func (s *Server) handleGetMe(w http.ResponseWriter, r *http.Request) {
	user := currentUser(r)
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":   true,
		"user": user,
	})
}

func (s *Server) handleUpdateMe(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Nickname  *string `json:"nickname"`
		AvatarURL *string `json:"avatar_url"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	if req.Nickname != nil && len([]rune(*req.Nickname)) > 32 {
		writeError(w, http.StatusBadRequest, "invalid_nickname", "昵称最多 32 个字符")
		return
	}
	if req.AvatarURL != nil && len(*req.AvatarURL) > 512 {
		writeError(w, http.StatusBadRequest, "invalid_avatar", "头像地址过长")
		return
	}
	user := currentUser(r)
	updated, err := s.store.UpdateUserProfile(r.Context(), user.ID, req.Nickname, req.AvatarURL, s.nowFn().Unix())
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "更新资料失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "user": updated})
}

func (s *Server) handleChangePassword(w http.ResponseWriter, r *http.Request) {
	var req struct {
		OldPassword string `json:"old_password"`
		NewPassword string `json:"new_password"`
	}
	if err := readJSON(r, &req, 4096); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请求参数无效")
		return
	}
	user := currentUser(r)
	if !security.VerifyPassword(req.OldPassword, user.PasswordHash) {
		writeError(w, http.StatusUnauthorized, "wrong_password", "原密码错误")
		return
	}
	newHash, err := security.HashPassword(req.NewPassword)
	if err != nil {
		writeError(w, http.StatusBadRequest, "weak_password", "新密码长度需为 8 至 128 位")
		return
	}
	if err := s.store.UpdateUserPassword(r.Context(), user.ID, newHash, s.nowFn().Unix()); err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "修改密码失败")
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true})
}

func (s *Server) handleDeleteMe(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Password string `json:"password"`
	}
	if err := readJSON(r, &req, 2048); err != nil {
		writeError(w, http.StatusBadRequest, "bad_request", "请提供当前密码确认注销")
		return
	}
	user := currentUser(r)
	if !security.VerifyPassword(req.Password, user.PasswordHash) {
		writeError(w, http.StatusUnauthorized, "wrong_password", "密码验证失败")
		return
	}
	keys, err := s.store.DeleteUserAccount(r.Context(), user.ID, s.nowFn().Unix())
	if err != nil {
		writeError(w, http.StatusInternalServerError, "internal_error", "注销失败")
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
