package storage

import (
	"context"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"net/http"
	"net/url"
	"sort"
	"strconv"
	"strings"
	"time"
)

// ObjectStorage abstracts direct-to-object-store presigned transfers (zero VPS binary relay).
type ObjectStorage interface {
	Enabled() bool
	PresignPut(objectKey, contentType string, sizeBytes int64, ttl time.Duration) (string, error)
	PresignGet(objectKey string, ttl time.Duration) (string, error)
	DeleteObject(ctx context.Context, objectKey string) error
}

// R2Client implements AWS Signature V4 presigning and S3 DELETE for Cloudflare R2 (or any S3-compatible store).
type R2Client struct {
	Endpoint     string // e.g. https://<account_id>.r2.cloudflarestorage.com
	Bucket       string
	Region       string // "auto" for R2
	AccessKeyID  string
	SecretKey    string
	PublicDomain string // optional custom public CDN base URL
	HTTPClient   *http.Client
}

func NewR2Client(endpoint, bucket, region, accessKeyID, secretKey, publicDomain string) *R2Client {
	if region == "" {
		region = "auto"
	}
	return &R2Client{
		Endpoint:     strings.TrimRight(endpoint, "/"),
		Bucket:       strings.Trim(bucket, "/"),
		Region:       region,
		AccessKeyID:  accessKeyID,
		SecretKey:    secretKey,
		PublicDomain: strings.TrimRight(publicDomain, "/"),
		HTTPClient:   &http.Client{Timeout: 10 * time.Second},
	}
}

func (c *R2Client) Enabled() bool {
	return c != nil && c.Endpoint != "" && c.Bucket != "" && c.AccessKeyID != "" && c.SecretKey != ""
}

func (c *R2Client) PresignPut(objectKey, contentType string, sizeBytes int64, ttl time.Duration) (string, error) {
	if !c.Enabled() {
		return "", fmt.Errorf("R2 storage is not configured")
	}
	_ = contentType
	_ = sizeBytes
	return c.presign("PUT", objectKey, ttl, time.Now().UTC())
}

func (c *R2Client) PresignGet(objectKey string, ttl time.Duration) (string, error) {
	if !c.Enabled() {
		return "", fmt.Errorf("R2 storage is not configured")
	}
	return c.presign("GET", objectKey, ttl, time.Now().UTC())
}

func (c *R2Client) DeleteObject(ctx context.Context, objectKey string) error {
	if !c.Enabled() {
		return nil
	}
	u, err := c.objectURL(objectKey)
	if err != nil {
		return err
	}
	now := time.Now().UTC()
	amzDate := now.Format("20060102T150405Z")
	dateStamp := now.Format("20060102")
	payloadHash := sha256Hex("")

	req, err := http.NewRequestWithContext(ctx, http.MethodDelete, u.String(), nil)
	if err != nil {
		return err
	}
	req.Header.Set("Host", u.Host)
	req.Header.Set("x-amz-date", amzDate)
	req.Header.Set("x-amz-content-sha256", payloadHash)

	signedHeaders := "host;x-amz-content-sha256;x-amz-date"
	canonicalHeaders := fmt.Sprintf("host:%s\nx-amz-content-sha256:%s\nx-amz-date:%s\n", u.Host, payloadHash, amzDate)
	canonicalReq := strings.Join([]string{
		http.MethodDelete,
		canonicalURI(u.EscapedPath()),
		"",
		canonicalHeaders,
		signedHeaders,
		payloadHash,
	}, "\n")

	scope := fmt.Sprintf("%s/%s/s3/aws4_request", dateStamp, c.Region)
	stringToSign := strings.Join([]string{
		"AWS4-HMAC-SHA256",
		amzDate,
		scope,
		sha256Hex(canonicalReq),
	}, "\n")
	sig := hex.EncodeToString(hmacSHA256(signingKey(c.SecretKey, dateStamp, c.Region, "s3"), stringToSign))
	auth := fmt.Sprintf("AWS4-HMAC-SHA256 Credential=%s/%s, SignedHeaders=%s, Signature=%s",
		c.AccessKeyID, scope, signedHeaders, sig)
	req.Header.Set("Authorization", auth)

	resp, err := c.HTTPClient.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 200 && resp.StatusCode < 300 || resp.StatusCode == http.StatusNotFound {
		return nil
	}
	return fmt.Errorf("r2 delete returned status %d", resp.StatusCode)
}

func (c *R2Client) objectURL(objectKey string) (*url.URL, error) {
	base, err := url.Parse(c.Endpoint)
	if err != nil {
		return nil, err
	}
	key := strings.TrimLeft(objectKey, "/")
	base.Path = strings.TrimRight(base.Path, "/") + "/" + c.Bucket + "/" + key
	return base, nil
}

func (c *R2Client) presign(method, objectKey string, ttl time.Duration, now time.Time) (string, error) {
	u, err := c.objectURL(objectKey)
	if err != nil {
		return "", err
	}
	amzDate := now.Format("20060102T150405Z")
	dateStamp := now.Format("20060102")
	scope := fmt.Sprintf("%s/%s/s3/aws4_request", dateStamp, c.Region)
	expires := int(ttl.Seconds())
	if expires < 60 {
		expires = 60
	}
	if expires > 604800 {
		expires = 604800
	}

	query := url.Values{}
	query.Set("X-Amz-Algorithm", "AWS4-HMAC-SHA256")
	query.Set("X-Amz-Credential", c.AccessKeyID+"/"+scope)
	query.Set("X-Amz-Date", amzDate)
	query.Set("X-Amz-Expires", strconv.Itoa(expires))
	query.Set("X-Amz-SignedHeaders", "host")

	canonicalQuery := encodeCanonicalQuery(query)
	canonicalHeaders := fmt.Sprintf("host:%s\n", u.Host)
	canonicalReq := strings.Join([]string{
		method,
		canonicalURI(u.EscapedPath()),
		canonicalQuery,
		canonicalHeaders,
		"host",
		"UNSIGNED-PAYLOAD",
	}, "\n")

	stringToSign := strings.Join([]string{
		"AWS4-HMAC-SHA256",
		amzDate,
		scope,
		sha256Hex(canonicalReq),
	}, "\n")
	sig := hex.EncodeToString(hmacSHA256(signingKey(c.SecretKey, dateStamp, c.Region, "s3"), stringToSign))
	u.RawQuery = canonicalQuery + "&X-Amz-Signature=" + sig
	return u.String(), nil
}

func canonicalURI(escapedPath string) string {
	if escapedPath == "" {
		return "/"
	}
	return escapedPath
}

func encodeCanonicalQuery(v url.Values) string {
	keys := make([]string, 0, len(v))
	for k := range v {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	var parts []string
	for _, k := range keys {
		vals := append([]string(nil), v[k]...)
		sort.Strings(vals)
		for _, val := range vals {
			parts = append(parts, awsEscape(k)+"="+awsEscape(val))
		}
	}
	return strings.Join(parts, "&")
}

func awsEscape(s string) string {
	escaped := url.QueryEscape(s)
	return strings.ReplaceAll(escaped, "+", "%20")
}

func hmacSHA256(key []byte, data string) []byte {
	mac := hmac.New(sha256.New, key)
	mac.Write([]byte(data))
	return mac.Sum(nil)
}

func signingKey(secret, dateStamp, region, service string) []byte {
	kDate := hmacSHA256([]byte("AWS4"+secret), dateStamp)
	kRegion := hmacSHA256(kDate, region)
	kService := hmacSHA256(kRegion, service)
	return hmacSHA256(kService, "aws4_request")
}

func sha256Hex(s string) string {
	sum := sha256.Sum256([]byte(s))
	return hex.EncodeToString(sum[:])
}
