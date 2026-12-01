package storage

import (
	"net/url"
	"strings"
	"testing"
	"time"
)

func TestR2PresignURLs(t *testing.T) {
	c := NewR2Client("https://acct123.r2.cloudflarestorage.com", "mogo-sync", "auto", "AKIDTEST", "SECRETTEST", "")
	if !c.Enabled() {
		t.Fatal("expected R2Client to be enabled")
	}

	putURL, err := c.PresignPut("sync/1/2/wp.jpg", "image/jpeg", 102400, 5*time.Minute)
	if err != nil {
		t.Fatalf("PresignPut failed: %v", err)
	}
	u, err := url.Parse(putURL)
	if err != nil {
		t.Fatalf("parse putURL: %v", err)
	}
	if u.Host != "acct123.r2.cloudflarestorage.com" || u.Path != "/mogo-sync/sync/1/2/wp.jpg" {
		t.Fatalf("unexpected put URL host/path: %s", putURL)
	}
	q := u.Query()
	if q.Get("X-Amz-Algorithm") != "AWS4-HMAC-SHA256" || q.Get("X-Amz-Expires") != "300" || len(q.Get("X-Amz-Signature")) != 64 {
		t.Fatalf("missing or invalid SigV4 query params: %v", q)
	}
	if !strings.Contains(q.Get("X-Amz-Credential"), "/auto/s3/aws4_request") {
		t.Fatalf("unexpected credential scope: %s", q.Get("X-Amz-Credential"))
	}

	getURL, err := c.PresignGet("sync/1/2/wp.jpg", 15*time.Minute)
	if err != nil {
		t.Fatalf("PresignGet failed: %v", err)
	}
	ug, err := url.Parse(getURL)
	if err != nil {
		t.Fatalf("parse getURL: %v", err)
	}
	if ug.Query().Get("X-Amz-Expires") != "900" || len(ug.Query().Get("X-Amz-Signature")) != 64 {
		t.Fatalf("unexpected get presign query: %v", ug.Query())
	}
}
