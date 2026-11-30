package handlers

import (
	"strconv"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/gin-gonic/gin"
	"github.com/prometheus/client_golang/prometheus"
	"github.com/prometheus/client_golang/prometheus/promauto"
	"github.com/prometheus/client_golang/prometheus/promhttp"
)

// Module-level metrics (registered via promauto into the default registry, in-process singletons).
var (
	httpRequestsTotal = promauto.NewCounterVec(prometheus.CounterOpts{
		Name: "wingman_http_requests_total",
		Help: "Total number of HTTP requests processed, partitioned by method, route pattern and status code.",
	}, []string{"method", "route", "status"})

	activeWebsocketConnections = promauto.NewGauge(prometheus.GaugeOpts{
		Name: "wingman_active_websocket_connections",
		Help: "Current number of dashboard WebSocket connections.",
	})

	registeredAgents = promauto.NewGauge(prometheus.GaugeOpts{
		Name: "wingman_registered_agents",
		Help: "Current number of registered runtime agents (outbound connections).",
	})

	serverUptimeSeconds = promauto.NewGauge(prometheus.GaugeOpts{
		Name: "wingman_uptime_seconds",
		Help: "Seconds since the orchestrator server started.",
	})
)

// MetricsHandler runtime metrics endpoint.
// hub/registry are injected via minimal interfaces, matching the anonymous interface style of ScreenshotHandler.
type MetricsHandler struct {
	hub       interface{ ConnectionCount() int }
	registry  *agent.Registry
	startedAt time.Time
}

// NewMetricsHandler creates the metrics handler. startedAt is the process start time passed in by main during wiring.
func NewMetricsHandler(hub interface{ ConnectionCount() int }, registry *agent.Registry, startedAt time.Time) *MetricsHandler {
	return &MetricsHandler{
		hub:       hub,
		registry:  registry,
		startedAt: startedAt,
	}
}

// RequestCounter is a request-counting middleware: accumulates total requests by method/route pattern/status code.
// Uses the FullPath() route pattern (e.g. /api/v1/metrics) as the label to avoid high cardinality;
// unmatched routes are recorded as "unmatched".
func (h *MetricsHandler) RequestCounter() gin.HandlerFunc {
	return func(c *gin.Context) {
		c.Next()

		route := c.FullPath()
		if route == "" {
			route = "unmatched"
		}
		httpRequestsTotal.WithLabelValues(c.Request.Method, route, strconv.Itoa(c.Writer.Status())).Inc()
	}
}

// HandleMetrics Prometheus metrics endpoint
// @Summary      Prometheus runtime metrics
// @Description  Outputs Prometheus text format: wingman_http_requests_total (total requests, by method/route/status), wingman_active_websocket_connections (active dashboard WebSocket connections), wingman_registered_agents (registered runtime agents), wingman_uptime_seconds (server uptime), along with the default Go runtime/process metrics
// @Tags         metrics
// @Produce      text/plain
// @Security     BearerAuth
// @Success      200  {string}  string  "Prometheus text format metrics"
// @Failure      401  {object}  ErrorResponse
// @Router       /v1/metrics [get]
func (h *MetricsHandler) HandleMetrics(c *gin.Context) {
	// Refresh live gauges on pull (connection count / agent count sampled per scrape)
	if h.hub != nil {
		activeWebsocketConnections.Set(float64(h.hub.ConnectionCount()))
	}
	if h.registry != nil {
		registeredAgents.Set(float64(len(h.registry.List())))
	}
	serverUptimeSeconds.Set(time.Since(h.startedAt).Seconds())

	promhttp.Handler().ServeHTTP(c.Writer, c.Request)
}
