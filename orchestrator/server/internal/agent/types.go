package agent

// AgentStatus is the agent status
type AgentStatus string

const (
	StatusOnline  AgentStatus = "online"
	StatusIdle    AgentStatus = "idle"
	StatusBusy    AgentStatus = "busy"
	StatusOffline AgentStatus = "offline"
	StatusError   AgentStatus = "error"
)

// ResourceStats holds resource statistics
type ResourceStats struct {
	CPU     CPUStats     `json:"cpu"`
	Memory  MemoryStats  `json:"memory"`
	Disk    DiskStats    `json:"disk"`
	Network NetworkStats `json:"network"`
	System  SystemStats  `json:"system"`
}

// CPUStats holds CPU statistics
type CPUStats struct {
	Usage float64 `json:"usage"`
	Cores int     `json:"cores"`
	Model string  `json:"model"`
}

// MemoryStats holds memory statistics
type MemoryStats struct {
	Total     uint64  `json:"total"`
	Available uint64  `json:"available"`
	Usage     float64 `json:"usage"`
}

// DiskStats holds disk statistics
type DiskStats struct {
	Total     uint64  `json:"total"`
	Available uint64  `json:"available"`
	Usage     float64 `json:"usage"`
}

// NetworkStats holds network statistics
type NetworkStats struct {
	Up       uint64 `json:"up"`
	Down     uint64 `json:"down"`
	LocalIP  string `json:"localIp"`
	PublicIP string `json:"publicIp"`
}

// SystemStats holds system information
type SystemStats struct {
	Temperature float64 `json:"temperature"`
	OS          string  `json:"os"`
	Arch        string  `json:"arch"`
}
