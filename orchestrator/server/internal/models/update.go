package models

import "gorm.io/gorm"

// UpdateRelease auto-update release record (ROADMAP M8.1 auto-update):
// admin publishes an artifact (multipart upload of an installer package) → the DB stores metadata + sha256,
// the artifact file body is stored under UpdatesDir/<channel>/<platform>-<arch>/.
// runtime/clients fetch the latest manifest via the public GET /api/v1/update/latest and
// pull the artifact via GET /api/v1/update/download/:id (only the version and checksum values
// are exposed, with no sensitive data).
// Re-publishing the same channel+platform+arch+version is rejected with 409 (versions are immutable,
// to avoid invalidating the already-distributed sha256).
type UpdateRelease struct {
	gorm.Model
	// Channel release channel (stable/beta/nightly); queries default to stable.
	Channel string `gorm:"size:32;index;not null" json:"channel"`
	// Platform target platform (windows/macos/linux).
	Platform string `gorm:"size:32;index;not null" json:"platform"`
	// Arch target architecture (amd64/arm64).
	Arch string `gorm:"size:32;index;not null" json:"arch"`
	// Version semantic version (x.y.z[-suffix], e.g. 1.2.3, 1.2.3-beta.1).
	Version string `gorm:"size:64;index;not null" json:"version"`
	// FileName artifact file name (the on-disk name; the server performs path-safety validation).
	FileName string `gorm:"size:256;not null" json:"fileName"`
	// Size size in bytes (measured by the server; client claims are not trusted).
	Size int64 `gorm:"not null;default:0" json:"size"`
	// Sha256 sha256 hex (64 characters, measured by the server).
	Sha256 string `gorm:"size:64;not null" json:"sha256"`
	// Notes release notes (human-readable).
	Notes string `gorm:"size:2048;not null;default:''" json:"notes"`
	// Mandatory force-update flag (the client uses it to decide whether skipping is allowed).
	Mandatory bool `gorm:"not null;default:false" json:"mandatory"`
	// CreatedBy publisher (admin username), for auditing.
	CreatedBy string `gorm:"size:128;not null;default:''" json:"createdBy"`
}
