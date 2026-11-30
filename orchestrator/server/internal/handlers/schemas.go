package handlers

// ErrorResponse is the unified error response envelope (shared by all non-2xx endpoints).
type ErrorResponse struct {
	// Success is always false
	Success bool `json:"success" example:"false"`
	// Error is a human-readable error description
	Error string `json:"error" example:"insufficient permissions"`
}

// BatchSummaryResponse is the batch-operation response envelope.
type BatchSummaryResponse struct {
	// Success is always true (partial failures do not count as an overall
	// failure; per-target results are in data.results)
	Success bool `json:"success" example:"true"`
	// Data holds the batch result summary
	Data BatchSummary `json:"data"`
}
