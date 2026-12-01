package notify

import (
	"crypto/tls"
	"fmt"
	"log"
	"net/smtp"
	"strings"
)

type CodeSender interface {
	SendCode(target, purpose, code string) error
}

type MultiSender struct {
	SMTPHost     string
	SMTPPort     int
	SMTPUser     string
	SMTPPassword string
	SMTPFrom     string
	DevMode      bool
}

func (s *MultiSender) SendCode(target, purpose, code string) error {
	if strings.Contains(target, "@") && s.SMTPHost != "" && s.SMTPFrom != "" {
		return s.sendEmail(target, purpose, code)
	}
	if s.DevMode {
		log.Printf("[DEV CODE] target=%s purpose=%s code=%s", target, purpose, code)
		return nil
	}
	if strings.Contains(target, "@") {
		return fmt.Errorf("SMTP is not configured for email verification")
	}
	return fmt.Errorf("SMS gateway is not configured")
}

func (s *MultiSender) sendEmail(to, purpose, code string) error {
	subject := "mogo 账号验证码"
	action := "注册 mogo 账号"
	if purpose == "reset_password" {
		action = "重置 mogo 登录密码"
	}
	msg := fmt.Sprintf("From: %s\r\nTo: %s\r\nSubject: %s\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\n"+
		"您正在%s，验证码为：%s（10 分钟内有效）。如非本人操作请忽略。\r\n",
		s.SMTPFrom, to, subject, action, code)

	addr := fmt.Sprintf("%s:%d", s.SMTPHost, s.SMTPPort)
	var auth smtp.Auth
	if s.SMTPUser != "" {
		auth = smtp.PlainAuth("", s.SMTPUser, s.SMTPPassword, s.SMTPHost)
	}
	if s.SMTPPort == 465 {
		conn, err := tls.Dial("tcp", addr, &tls.Config{ServerName: s.SMTPHost, MinVersion: tls.VersionTLS12})
		if err != nil {
			return err
		}
		defer conn.Close()
		client, err := smtp.NewClient(conn, s.SMTPHost)
		if err != nil {
			return err
		}
		defer client.Quit()
		if auth != nil {
			if err := client.Auth(auth); err != nil {
				return err
			}
		}
		if err := client.Mail(s.SMTPFrom); err != nil {
			return err
		}
		if err := client.Rcpt(to); err != nil {
			return err
		}
		w, err := client.Data()
		if err != nil {
			return err
		}
		if _, err := w.Write([]byte(msg)); err != nil {
			return err
		}
		return w.Close()
	}
	return smtp.SendMail(addr, auth, s.SMTPFrom, []string{to}, []byte(msg))
}
