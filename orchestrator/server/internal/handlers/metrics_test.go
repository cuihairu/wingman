package handlers

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
	"github.com/gin-gonic/gin"
	"github.com/prometheus/client_golang/prometheus/testutil"
)

// stubConnectionCounter lets the metrics endpoint be tested without a real Hub.
type stubConnectionCounter struct{ count int }

func (s *stubConnectionCounter) ConnectionCount() int { return s.count }

func newMetricsTestRouter(hub interface{ ConnectionCount() int }, registry *agent.Registry) (*gin.Engine, *MetricsHandler) {
	gin.SetMode(gin.TestMode)
	h := NewMetricsHandler(hub, registry, time.Now().Add(-90*time.Second))
	r := gin.New()
	r.Use(h.RequestCounter())
	r.GET("/metrics", h.HandleMetrics)
	r.GET("/ping", func(c *gin.Context) { c.JSON(http.StatusOK, gin.H{"success": true}) })
	return r, h
}

// The request-counting middleware should accumulate requests by method/route/status.
func TestMetricsRequestCounter(t *testing.T) {
	r, _ := newMetricsTestRouter(&stubConnectionCounter{count: 2}, nil)

	for i := 0; i < 3; i++ {
		w := httptest.NewRecorder()
		r.ServeHTTP(w, httptest.NewRequest(http.MethodGet, "/ping", nil))
		if w.Code != http.StatusOK {
			t.Fatalf("expected 200, got %d", w.Code)
		}
	}
	// Unmatched routes are counted under "unmatched"
	w := httptest.NewRecorder()
	r.ServeHTTP(w, httptest.NewRequest(http.MethodGet, "/nope", nil))
	if w.Code != http.StatusNotFound {
		t.Fatalf("expected 404, got %d", w.Code)
	}

	if got := testutil.ToFloat64(httpRequestsTotal.WithLabelValues(http.MethodGet, "/ping", "200")); got < 3 {
		t.Errorf("expected >=3 requests counted for /ping, got %v", got)
	}
	if got := testutil.ToFloat64(httpRequestsTotal.WithLabelValues(http.MethodGet, "unmatched", "404")); got < 1 {
		t.Errorf("expected >=1 request counted for unmatched, got %v", got)
	}
}

// The metrics endpoint should emit Prometheus text format including connection/agent/uptime/request-count metrics.
func TestMetricsEndpointOutput(t *testing.T) {
	r, _ := newMetricsTestRouter(&stubConnectionCounter{count: 5}, nil)

	w := httptest.NewRecorder()
	r.ServeHTTP(w, httptest.NewRequest(http.MethodGet, "/metrics", nil))

	if w.Code != http.StatusOK {
		t.Fatalf("expected 200, got %d", w.Code)
	}
	if ct := w.Header().Get("Content-Type"); !strings.Contains(ct, "text/plain") {
		t.Errorf("expected text/plain content type, got %q", ct)
	}

	body := w.Body.String()
	for _, metric := range []string{
		"wingman_http_requests_total",
		"wingman_active_websocket_connections",
		"wingman_registered_agents",
		"wingman_uptime_seconds",
	} {
		if !strings.Contains(body, metric) {
			t.Errorf("metrics output should contain %s", metric)
		}
	}

	// Active connection count comes from the injected counter; uptime is anchored at a start 90s ago
	if !strings.Contains(body, "wingman_active_websocket_connections 5") {
		t.Errorf("active websocket connections should be 5, got:\n%s", body)
	}
	if !strings.Contains(body, "wingman_uptime_seconds 9") {
		t.Errorf("uptime should be ~90s, got:\n%s", body)
	}
}

// Requests to the metrics endpoint itself should also be counted (route=/metrics).
func TestMetricsEndpointCountsItself(t *testing.T) {
	r, _ := newMetricsTestRouter(&stubConnectionCounter{}, nil)

	w := httptest.NewRecorder()
	r.ServeHTTP(w, httptest.NewRequest(http.MethodGet, "/metrics", nil))
	if w.Code != http.StatusOK {
		t.Fatalf("expected 200, got %d", w.Code)
	}
	if got := testutil.ToFloat64(
		httpRequestsTotal.WithLabelValues(http.MethodGet, "/metrics", "200")); got < 1 {
		t.Errorf("metrics endpoint should count itself, got %v", got)
	}
}

// With a real registry injected (empty registry), the endpoint correctly outputs registered_agents=0.
func TestMetricsWithRealRegistry(t *testing.T) {
	hub := websocket.NewHub()
	r, _ := newMetricsTestRouter(hub, agent.NewRegistry(hub))

	w := httptest.NewRecorder()
	r.ServeHTTP(w, httptest.NewRequest(http.MethodGet, "/metrics", nil))
	if w.Code != http.StatusOK {
		t.Fatalf("expected 200, got %d", w.Code)
	}
	if !strings.Contains(w.Body.String(), "wingman_registered_agents 0") {
		t.Errorf("registered agents should be 0, got:\n%s", w.Body.String())
	}
}
