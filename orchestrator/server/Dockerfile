FROM golang:1.26-alpine AS builder

WORKDIR /build

# Install build dependencies (gcc + musl-dev required for CGO / go-sqlite3)
# TLS flakiness from the self-hosted runner to external sources makes apk fail
# on some packages (2026-11-11 deploy losing streak); retry 3 times + apk info
# verification as a fallback, same approach as the screenshot Dockerfile
RUN for i in 1 2 3; do \
      apk add --no-cache git ca-certificates gcc musl-dev && break; \
      [ "$i" -lt 3 ] && sleep 10; \
    done && apk info -e git ca-certificates gcc musl-dev

# Copy go mod files. proxy.golang.org trips on the same runner-side TLS
# flakiness as apk (2026-11-30 deploy run 46405823669: "unexpected EOF" on
# golang.org/x/sys .mod); retry 3 times the same way, then verify the cache
# against go.sum so a torn download never reaches the build.
COPY go.mod go.sum ./
RUN for i in 1 2 3; do \
      go mod download && break; \
      [ "$i" -lt 3 ] && sleep 10; \
    done && go mod verify

# Copy source code
COPY . .

# Build the server (CGO_ENABLED=1 required: go-sqlite3 needs cgo)
RUN CGO_ENABLED=1 GOOS=linux go build -o wingman-server .

# Runtime stage
FROM alpine:latest

RUN for i in 1 2 3; do \
      apk add --no-cache ca-certificates tzdata sqlite-libs && break; \
      [ "$i" -lt 3 ] && sleep 10; \
    done && apk info -e ca-certificates tzdata sqlite-libs

# Non-root runtime account (uid/gid 10001). The data volumes wingman-data /
# wingman-scripts have their ownership migrated to this uid by the deploy leg
# (a named volume inherits the image directory ownership on first mount, which
# only applies to brand-new volumes; existing root-owned volumes must be
# chowned explicitly, see deploy-server.yml).
RUN addgroup -S -g 10001 wingman \
 && adduser -S -u 10001 -G wingman -h /app -s /sbin/nologin wingman

WORKDIR /app

# Copy binary from builder
COPY --from=builder /build/wingman-server .

# Create necessary directories
RUN mkdir -p /app/data /app/scripts \
 && chown -R wingman:wingman /app

USER wingman

# Expose ports
# 9527 - HTTP API
# 8888 - Agent TCP connection
EXPOSE 9527 8888

# Environment variables
ENV WINGMAN_HOST=0.0.0.0
ENV WINGMAN_PORT=9527
ENV WINGMAN_DB_PATH=/app/data/wingman.db
ENV WINGMAN_STATIC_DIR=/app/static
ENV WINGMAN_AGENT_ADDR=0.0.0.0:8888
ENV WINGMAN_SCRIPTS_DIR=/app/scripts

# Health check (probe the TCP listener; '/' returns 404 which is fine —
# wget --spider treats any HTTP response as success with --server-response,
# but 4xx/5xx exit non-zero by default, so check the login endpoint instead).
HEALTHCHECK --interval=10s --timeout=3s --start-period=10s --retries=3 \
  CMD wget -q -O /dev/null --spider http://localhost:9527/swagger/index.html || exit 1

# Run the server
CMD ["./wingman-server"]
