package middleware

import (
	"fmt"

	"github.com/gin-gonic/gin"
)

// RequestLogFormatter request log formatter, used by gin.LoggerWithFormatter.
// Output format:
//
//	[INFO] 2024-01-01 12:00:00 | 200 | 15ms | GET /api/v1/agents
//
// Latency is the standard time.Duration string (µs for sub-millisecond, s for seconds and above).
func RequestLogFormatter(param gin.LogFormatterParams) string {
	return fmt.Sprintf("[INFO] %s | %d | %v | %s %s\n",
		param.TimeStamp.Format("2006-01-02 15:04:05"),
		param.StatusCode,
		param.Latency,
		param.Method,
		param.Path,
	)
}
