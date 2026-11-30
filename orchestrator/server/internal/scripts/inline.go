package scripts

import (
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

// MaxInlineScriptSize is the size cap for script content delivered inline
// via run_script. The frame protocol caps at 16MB, so this leaves ample
// headroom; oversized scripts should be split or delivered via asset
// distribution (A4).
const MaxInlineScriptSize = 1 << 20

// ErrScriptTooLarge means the script content exceeds MaxInlineScriptSize.
var ErrScriptTooLarge = errors.New("script too large")

// ReadInline reads script content for inline delivery (agents without a
// server-side filesystem, such as Android, depend on the content field;
// desktop runtimes ignore content and keep using path, for backward
// compatibility).
// See docs/android-agent-design.md §3.2. Returns ErrScriptTooLarge when over
// the cap.
func ReadInline(path string) ([]byte, error) {
	content, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	if len(content) > MaxInlineScriptSize {
		return nil, fmt.Errorf("%w: %d bytes (max %d)",
			ErrScriptTooLarge, len(content), MaxInlineScriptSize)
	}
	return content, nil
}

// Sha256Of is the version fingerprint of script content (lowercase hex).
// The run_script delivery payload carries contentSha256 and the Execution
// record stores scriptSha256 — content is the version: a content change is a
// version change, and both sides can be reconciled (script version
// management, development-todo 146).
func Sha256Of(content []byte) string {
	sum := sha256.Sum256(content)
	return hex.EncodeToString(sum[:])
}

// LanguageOf infers the script language from the file extension (Android A1
// only executes lua; an unknown extension returns an empty string and the
// agent side decides on its own).
func LanguageOf(path string) string {
	switch strings.ToLower(filepath.Ext(path)) {
	case ".lua":
		return "lua"
	case ".py":
		return "python"
	default:
		return ""
	}
}
