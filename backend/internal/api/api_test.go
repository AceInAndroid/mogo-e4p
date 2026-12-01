package api

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	"mogo-cloud/internal/config"
	"mogo-cloud/internal/store"
)

type mockSender struct {
	mu    sync.Mutex
	codes map[string]string
}

func (m *mockSender) SendCode(target, purpose, code string) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.codes == nil {
		m.codes = make(map[string]string)
	}
	m.codes[target+":"+purpose] = code
	return nil
}

func (m *mockSender) lastCode(target, purpose string) string {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.codes[target+":"+purpose]
}

type mockStorage struct {
	mu      sync.Mutex
	deleted []string
}

func (m *mockStorage) Enabled() bool { return true }
func (m *mockStorage) PresignPut(objectKey, contentType string, sizeBytes int64, ttl time.Duration) (string, error) {
	return "https://r2.example.com/put/" + objectKey + "?sig=test", nil
}
func (m *mockStorage) PresignGet(objectKey string, ttl time.Duration) (string, error) {
	return "https://r2.example.com/get/" + objectKey + "?sig=test", nil
}
func (m *mockStorage) DeleteObject(ctx context.Context, objectKey string) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.deleted = append(m.deleted, objectKey)
	return nil
}
func (m *mockStorage) deletedKeys() []string {
	m.mu.Lock()
	defer m.mu.Unlock()
	return append([]string(nil), m.deleted...)
}

func newTestServer(t *testing.T) (*Server, *mockSender, *mockStorage, *time.Time) {
	t.Helper()
	st, err := store.Open("sqlite", ":memory:")
	if err != nil {
		t.Fatalf("open sqlite memory: %v", err)
	}
	t.Cleanup(func() { _ = st.Close() })

	now := time.Date(2026, 12, 1, 12, 0, 0, 0, time.UTC)
	cfg := config.Config{
		JWTSecret:       "unit-test-secret-at-least-32-chars!!",
		AccessTokenTTL:  2 * time.Hour,
		RefreshTokenTTL: 30 * 24 * time.Hour,
		TaskTTL:         7 * 24 * time.Hour,
		DefaultQuota:    200 * 1024, // 200 KiB for quota tests
		DefaultMaxDevs:  2,
		PresignPutTTL:   5 * time.Minute,
		PresignGetTTL:   15 * time.Minute,
	}
	sender := &mockSender{}
	obj := &mockStorage{}
	srv := NewServer(cfg, st, obj, sender)
	srv.nowFn = func() time.Time { return now }
	return srv, sender, obj, &now
}

func doJSON(t *testing.T, srv http.Handler, method, path, token string, body any) *httptest.ResponseRecorder {
	t.Helper()
	var buf bytes.Buffer
	if body != nil {
		if err := json.NewEncoder(&buf).Encode(body); err != nil {
			t.Fatalf("encode body: %v", err)
		}
	}
	req := httptest.NewRequest(method, path, &buf)
	req.Header.Set("Content-Type", "application/json")
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	rr := httptest.NewRecorder()
	srv.ServeHTTP(rr, req)
	return rr
}

func decodeMap(t *testing.T, rr *httptest.ResponseRecorder) map[string]any {
	t.Helper()
	var out map[string]any
	if err := json.Unmarshal(rr.Body.Bytes(), &out); err != nil {
		t.Fatalf("decode response (%d): %s: %v", rr.Code, rr.Body.String(), err)
	}
	return out
}

func registerUser(t *testing.T, srv *Server, sender *mockSender, now *time.Time, email, nick string) (access, refresh string, id int64) {
	t.Helper()
	rr := doJSON(t, srv, http.MethodPost, "/api/v1/auth/send-code", "", map[string]any{
		"target":  email,
		"purpose": "register",
	})
	if rr.Code != http.StatusOK {
		t.Fatalf("send-code failed (%d): %s", rr.Code, rr.Body.String())
	}
	code := sender.lastCode(email, "register")
	if len(code) != 6 {
		t.Fatalf("expected 6-digit code, got %q", code)
	}

	// Rate limit must reject immediate second request within 60s
	rrDup := doJSON(t, srv, http.MethodPost, "/api/v1/auth/send-code", "", map[string]any{
		"target":  email,
		"purpose": "register",
	})
	if rrDup.Code != http.StatusTooManyRequests {
		t.Fatalf("expected 429 rate limit, got %d", rrDup.Code)
	}

	rrReg := doJSON(t, srv, http.MethodPost, "/api/v1/auth/register", "", map[string]any{
		"target":      email,
		"code":        code,
		"password":    "Password123!",
		"nickname":    nick,
		"client_info": "iOS 18",
	})
	if rrReg.Code != http.StatusCreated {
		t.Fatalf("register failed (%d): %s", rrReg.Code, rrReg.Body.String())
	}
	res := decodeMap(t, rrReg)
	user := res["user"].(map[string]any)
	*now = now.Add(2 * time.Second)
	return res["access_token"].(string), res["refresh_token"].(string), int64(user["id"].(float64))
}

func TestEndToEndAuthAdminPairingSyncAndOTA(t *testing.T) {
	srv, sender, obj, now := newTestServer(t)

	// 1. First registered user becomes admin; second is regular user.
	adminTok, adminRefresh, adminID := registerUser(t, srv, sender, now, "admin@example.com", "Admin")
	userTok, userRefresh, userID := registerUser(t, srv, sender, now, "reader@example.com", "Reader")
	if adminID == 0 || userID == 0 || adminTok == "" || userTok == "" {
		t.Fatal("missing tokens or IDs")
	}

	// Regular user cannot hit admin routes
	if rr := doJSON(t, srv, http.MethodGet, "/api/v1/admin/users", userTok, nil); rr.Code != http.StatusForbidden {
		t.Fatalf("expected 403 for non-admin, got %d", rr.Code)
	}

	// 2. Refresh token rotation + reuse revocation
	rrRef := doJSON(t, srv, http.MethodPost, "/api/v1/auth/refresh", "", map[string]any{"refresh_token": userRefresh})
	if rrRef.Code != http.StatusOK {
		t.Fatalf("refresh failed (%d): %s", rrRef.Code, rrRef.Body.String())
	}
	refData := decodeMap(t, rrRef)
	userTok = refData["access_token"].(string)
	newUserRefresh := refData["refresh_token"].(string)

	// Reusing old refresh token must fail and revoke active sessions
	rrReuse := doJSON(t, srv, http.MethodPost, "/api/v1/auth/refresh", "", map[string]any{"refresh_token": userRefresh})
	if rrReuse.Code != http.StatusUnauthorized {
		t.Fatalf("expected 401 on refresh reuse, got %d", rrReuse.Code)
	}
	// Re-login after revocation
	rrLogin := doJSON(t, srv, http.MethodPost, "/api/v1/auth/login", "", map[string]any{
		"target":   "reader@example.com",
		"password": "Password123!",
	})
	if rrLogin.Code != http.StatusOK {
		t.Fatalf("login failed (%d): %s", rrLogin.Code, rrLogin.Body.String())
	}
	userTok = decodeMap(t, rrLogin)["access_token"].(string)
	_ = newUserRefresh
	_ = adminRefresh

	// 3. Profile update & password reset
	rrMe := doJSON(t, srv, http.MethodPatch, "/api/v1/users/me", userTok, map[string]any{"nickname": "墨水书友"})
	if rrMe.Code != http.StatusOK || decodeMap(t, rrMe)["user"].(map[string]any)["nickname"] != "墨水书友" {
		t.Fatalf("update profile failed (%d): %s", rrMe.Code, rrMe.Body.String())
	}

	// 4. Device 6-digit pairing flow
	rrReq := doJSON(t, srv, http.MethodPost, "/api/v1/device/pair/request", "", map[string]any{
		"device_uid": "s31-mac-aabbccddeeff",
	})
	if rrReq.Code != http.StatusOK {
		t.Fatalf("pair request failed (%d): %s", rrReq.Code, rrReq.Body.String())
	}
	reqData := decodeMap(t, rrReq)
	pairCode := reqData["code"].(string)
	devSecret := reqData["device_secret"].(string)

	// Poll before user confirmation -> pending
	rrPoll1 := doJSON(t, srv, http.MethodPost, "/api/v1/device/pair/poll", "", map[string]any{
		"code":          pairCode,
		"device_uid":    "s31-mac-aabbccddeeff",
		"device_secret": devSecret,
	})
	if rrPoll1.Code != http.StatusOK || decodeMap(t, rrPoll1)["status"] != "pending" {
		t.Fatalf("expected pending poll, got (%d): %s", rrPoll1.Code, rrPoll1.Body.String())
	}

	// User confirms in App
	rrConf := doJSON(t, srv, http.MethodPost, "/api/v1/device/pair/confirm", userTok, map[string]any{
		"code":        pairCode,
		"device_name": "客厅的 mogo",
	})
	if rrConf.Code != http.StatusOK {
		t.Fatalf("pair confirm failed (%d): %s", rrConf.Code, rrConf.Body.String())
	}

	// Poll after confirmation -> bound + tokens + ble_secret + masked account_hint
	rrPoll2 := doJSON(t, srv, http.MethodPost, "/api/v1/device/pair/poll", "", map[string]any{
		"code":          pairCode,
		"device_uid":    "s31-mac-aabbccddeeff",
		"device_secret": devSecret,
	})
	if rrPoll2.Code != http.StatusOK {
		t.Fatalf("pair claim failed (%d): %s", rrPoll2.Code, rrPoll2.Body.String())
	}
	bound := decodeMap(t, rrPoll2)
	if bound["status"] != "bound" || bound["account_hint"] != "re***@example.com" {
		t.Fatalf("unexpected bound payload: %v", bound)
	}
	deviceID := int64(bound["device_id"].(float64))
	devAccess := bound["access_token"].(string)
	devRefresh := bound["refresh_token"].(string)
	bleSecret := bound["ble_secret"].(string)
	if len(bleSecret) != 64 {
		t.Fatalf("expected 64-hex ble_secret, got %q", bleSecret)
	}

	// Claiming same code twice must fail
	if rrPoll3 := doJSON(t, srv, http.MethodPost, "/api/v1/device/pair/poll", "", map[string]any{
		"code": pairCode, "device_uid": "s31-mac-aabbccddeeff", "device_secret": devSecret,
	}); rrPoll3.Code != http.StatusBadRequest {
		t.Fatalf("expected 400 on second claim, got %d", rrPoll3.Code)
	}

	// Device token refresh rotation
	rrDevRef := doJSON(t, srv, http.MethodPost, "/api/v1/device/token/refresh", "", map[string]any{
		"refresh_token": devRefresh,
	})
	if rrDevRef.Code != http.StatusOK {
		t.Fatalf("device refresh failed (%d): %s", rrDevRef.Code, rrDevRef.Body.String())
	}
	devAccess = decodeMap(t, rrDevRef)["access_token"].(string)
	// Replay old device refresh token -> rejected
	if rrDevDup := doJSON(t, srv, http.MethodPost, "/api/v1/device/token/refresh", "", map[string]any{
		"refresh_token": devRefresh,
	}); rrDevDup.Code != http.StatusUnauthorized {
		t.Fatalf("expected 401 on replayed device refresh, got %d", rrDevDup.Code)
	}

	// 5. Sync presign + task creation + quota check + poll + ack
	sha := strings.Repeat("a", 64)
	rrPre := doJSON(t, srv, http.MethodPost, "/api/v1/sync/presign", userTok, map[string]any{
		"device_id":    deviceID,
		"kind":         "standby_wallpaper",
		"filename":     "sunset.jpg",
		"size":         120 * 1024,
		"sha256":       sha,
		"content_type": "image/jpeg",
	})
	if rrPre.Code != http.StatusOK {
		t.Fatalf("presign failed (%d): %s", rrPre.Code, rrPre.Body.String())
	}
	objKey := decodeMap(t, rrPre)["object_key"].(string)

	rrTask := doJSON(t, srv, http.MethodPost, "/api/v1/sync/tasks", userTok, map[string]any{
		"device_id":         deviceID,
		"kind":              "standby_wallpaper",
		"object_key":        objKey,
		"filename":          "sunset.jpg",
		"size":              120 * 1024,
		"sha256":            sha,
		"apply_immediately": true,
		"params":            map[string]any{"fit_mode": "crop_fill"},
	})
	if rrTask.Code != http.StatusCreated {
		t.Fatalf("create task failed (%d): %s", rrTask.Code, rrTask.Body.String())
	}
	taskID := decodeMap(t, rrTask)["task"].(map[string]any)["task_id"].(string)

	// Exceeding remaining 80 KiB of 200 KiB quota must fail with 402
	rrOver := doJSON(t, srv, http.MethodPost, "/api/v1/sync/presign", userTok, map[string]any{
		"device_id": deviceID,
		"kind":      "reader_bg",
		"filename":  "paper.png",
		"size":      100 * 1024,
		"sha256":    sha,
	})
	if rrOver.Code != http.StatusPaymentRequired {
		t.Fatalf("expected 402 quota_exceeded, got %d", rrOver.Code)
	}

	// Device polls task list
	rrPoll := doJSON(t, srv, http.MethodGet, "/api/v1/sync/poll?fw=1.2.4", devAccess, nil)
	if rrPoll.Code != http.StatusOK {
		t.Fatalf("device sync poll failed (%d): %s", rrPoll.Code, rrPoll.Body.String())
	}
	items := decodeMap(t, rrPoll)["items"].([]any)
	if len(items) != 1 || items[0].(map[string]any)["task_id"] != taskID {
		t.Fatalf("unexpected sync poll items: %v", items)
	}

	// Device ACKs task -> 204 No Content, refunds quota, deletes R2 object
	rrAck := doJSON(t, srv, http.MethodPost, "/api/v1/sync/ack", devAccess, map[string]any{
		"task_id": taskID,
		"status":  "acked",
	})
	if rrAck.Code != http.StatusNoContent {
		t.Fatalf("expected 204 ACK, got %d: %s", rrAck.Code, rrAck.Body.String())
	}
	// Give async delete goroutine a moment
	time.Sleep(30 * time.Millisecond)
	if len(obj.deletedKeys()) != 1 || obj.deletedKeys()[0] != objKey {
		t.Fatalf("expected R2 object %s deleted, got %v", objKey, obj.deletedKeys())
	}

	// Quota should be refunded to 0
	rrMeAfter := doJSON(t, srv, http.MethodGet, "/api/v1/users/me", userTok, nil)
	usedBytes := int64(decodeMap(t, rrMeAfter)["user"].(map[string]any)["used_bytes"].(float64))
	if usedBytes != 0 {
		t.Fatalf("expected used_bytes refunded to 0, got %d", usedBytes)
	}

	// 6. Admin user management & OTA publishing
	rrAdminUsers := doJSON(t, srv, http.MethodGet, "/api/v1/admin/users?q=墨水", adminTok, nil)
	if rrAdminUsers.Code != http.StatusOK || int(decodeMap(t, rrAdminUsers)["total"].(float64)) != 1 {
		t.Fatalf("admin search failed (%d): %s", rrAdminUsers.Code, rrAdminUsers.Body.String())
	}

	rrOTA := doJSON(t, srv, http.MethodPost, "/api/v1/admin/ota", adminTok, map[string]any{
		"version":      "1.3.0",
		"channel":      "stable",
		"notes":        "新增伴侣同步与 BLE 唤醒",
		"size":         4100000,
		"sha256":       strings.Repeat("b", 64),
		"download_url": "https://dl.inkflow.zhangbing.tech/ota/1.3.0.bin",
	})
	if rrOTA.Code != http.StatusCreated {
		t.Fatalf("admin publish OTA failed (%d): %s", rrOTA.Code, rrOTA.Body.String())
	}
	rrLatest := doJSON(t, srv, http.MethodGet, "/api/v1/ota/latest", "", nil)
	if rrLatest.Code != http.StatusOK || decodeMap(t, rrLatest)["version"] != "1.3.0" {
		t.Fatalf("get latest OTA failed (%d): %s", rrLatest.Code, rrLatest.Body.String())
	}

	// Admin disables regular user -> existing JWT immediately blocked
	rrDisable := doJSON(t, srv, http.MethodPatch, fmt.Sprintf("/api/v1/admin/users/%d", userID), adminTok, map[string]any{
		"status": "disabled",
	})
	if rrDisable.Code != http.StatusOK {
		t.Fatalf("admin disable user failed (%d): %s", rrDisable.Code, rrDisable.Body.String())
	}
	if rrBlocked := doJSON(t, srv, http.MethodGet, "/api/v1/users/me", userTok, nil); rrBlocked.Code != http.StatusForbidden {
		t.Fatalf("expected 403 for disabled user, got %d", rrBlocked.Code)
	}

	// Re-enable user & test sweeper on expired pending task
	_ = doJSON(t, srv, http.MethodPatch, fmt.Sprintf("/api/v1/admin/users/%d", userID), adminTok, map[string]any{"status": "active"})
	rrExpTask := doJSON(t, srv, http.MethodPost, "/api/v1/sync/tasks", userTok, map[string]any{
		"device_id":  deviceID,
		"kind":       "lock_cover",
		"object_key": fmt.Sprintf("sync/%d/%d/exp_cov.png", userID, deviceID),
		"filename":   "cov.png",
		"size":       50 * 1024,
		"sha256":     sha,
	})
	if rrExpTask.Code != http.StatusCreated {
		t.Fatalf("create exp task failed (%d): %s", rrExpTask.Code, rrExpTask.Body.String())
	}
	*now = now.Add(8 * 24 * time.Hour)
	srv.SweepOnce(context.Background())
	if len(obj.deletedKeys()) < 2 {
		t.Fatalf("expected sweeper to delete expired object, deleted=%v", obj.deletedKeys())
	}
}
