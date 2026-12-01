package main

import (
	"context"
	"log"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"mogo-cloud/internal/api"
	"mogo-cloud/internal/config"
	"mogo-cloud/internal/notify"
	"mogo-cloud/internal/security"
	"mogo-cloud/internal/storage"
	"mogo-cloud/internal/store"
)

func main() {
	cfg, err := config.Load()
	if err != nil {
		log.Fatalf("load config: %v", err)
	}

	st, err := store.Open(cfg.DBDriver, cfg.DSN)
	if err != nil {
		log.Fatalf("open store (%s): %v", cfg.DBDriver, err)
	}
	defer st.Close()

	if cfg.AdminEmail != "" && cfg.AdminPassword != "" {
		hash, err := security.HashPassword(cfg.AdminPassword)
		if err != nil {
			log.Fatalf("invalid ADMIN_BOOTSTRAP_PASSWORD: %v", err)
		}
		if err := st.EnsureBootstrapAdmin(context.Background(), cfg.AdminEmail, hash, cfg.DefaultQuota, cfg.DefaultMaxDevs, time.Now().UTC().Unix()); err != nil {
			log.Fatalf("bootstrap admin: %v", err)
		}
		log.Printf("admin user ensured: %s", cfg.AdminEmail)
	}

	r2 := storage.NewR2Client(cfg.R2Endpoint, cfg.R2Bucket, cfg.R2Region, cfg.R2AccessKeyID, cfg.R2SecretKey, cfg.R2PublicDomain)
	sender := &notify.MultiSender{
		SMTPHost:     cfg.SMTPHost,
		SMTPPort:     cfg.SMTPPort,
		SMTPUser:     cfg.SMTPUser,
		SMTPPassword: cfg.SMTPPassword,
		SMTPFrom:     cfg.SMTPFrom,
		DevMode:      cfg.DevMode,
	}

	srv := api.NewServer(cfg, st, r2, sender)
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	srv.StartSweeper(ctx)

	httpSrv := &http.Server{
		Addr:              cfg.ListenAddr,
		Handler:           srv,
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       20 * time.Second,
		WriteTimeout:      20 * time.Second,
		IdleTimeout:       60 * time.Second,
	}

	go func() {
		log.Printf("mogo-cloud listening on %s (db=%s r2=%v dev=%v)", cfg.ListenAddr, cfg.DBDriver, r2.Enabled(), cfg.DevMode)
		if err := httpSrv.ListenAndServe(); err != nil && err != http.ErrServerClosed {
			log.Fatalf("listen: %v", err)
		}
	}()

	sigCh := make(chan os.Signal, 1)
	signal.Notify(sigCh, syscall.SIGINT, syscall.SIGTERM)
	<-sigCh
	cancel()

	shutCtx, shutCancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer shutCancel()
	if err := httpSrv.Shutdown(shutCtx); err != nil {
		log.Printf("shutdown error: %v", err)
	}
}
