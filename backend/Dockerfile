FROM golang:1.26-alpine AS builder
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download
COPY . .
RUN CGO_ENABLED=0 GOOS=linux go build -trimpath -ldflags="-s -w" -o /out/mogo-cloud ./cmd/server

FROM alpine:3.21
RUN apk add --no-cache ca-certificates tzdata
WORKDIR /app
COPY --from=builder /out/mogo-cloud /usr/local/bin/mogo-cloud
RUN mkdir -p /app/data
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/mogo-cloud"]
