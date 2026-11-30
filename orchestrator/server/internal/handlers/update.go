package handlers

import (
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// UpdateHandler publishes auto-update releases and manifests (ROADMAP M8.1).
// Write endpoints sit under the admin route group; latest/download are public
// read-only (version numbers and checksums only, no sensitive data) for
// runtime/client outbound polling (architecture constraint: the runtime only
// makes outbound connections to the Go server, not through the JWT transport
// channel).
type UpdateHandler struct {
	db  *gorm.DB
	dir string // artifact root directory (config.UpdatesDir)
}

func NewUpdateHandler(db *gorm.DB, dir string) *UpdateHandler {
	return &UpdateHandler{db: db, dir: dir}
}

var updateVersionRe = regexp.MustCompile(`^\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$`)
var updateNameRe = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]{0,254}$`)

// compareUpdateVersions performs semantic version comparison (same semantics
// as the C++ client lib/wingman update.cpp compareVersions): compare the x.y.z
// numeric components first; if the triples are equal, a release outranks a
// prerelease (1.2.3 > 1.2.3-beta.1); if both are equal, compare suffixes
// lexicographically.
func compareUpdateVersions(a, b string) int {
	an, as := splitUpdateVersion(a)
	bn, bs := splitUpdateVersion(b)
	for i := 0; i < 3; i++ {
		if an[i] != bn[i] {
			if an[i] < bn[i] {
				return -1
			}
			return 1
		}
	}
	if as == bs {
		return 0
	}
	if as == "" {
		return 1 // release outranks prerelease
	}
	if bs == "" {
		return -1
	}
	if as < bs {
		return -1
	}
	return 1
}

func splitUpdateVersion(v string) ([3]int, string) {
	var nums [3]int
	main, _, _ := strings.Cut(v, "+") // build metadata is excluded from comparison (semver §10)
	if idx := strings.IndexByte(main, '-'); idx >= 0 {
		if n, err := parseUpdateTriple(main[:idx]); err == nil {
			nums = n
		}
		return nums, main[idx+1:]
	}
	if n, err := parseUpdateTriple(main); err == nil {
		nums = n
	}
	return nums, ""
}

func parseUpdateTriple(s string) ([3]int, error) {
	var nums [3]int
	parts := strings.Split(s, ".")
	if len(parts) != 3 {
		return nums, fmt.Errorf("bad triple %q", s)
	}
	for i, p := range parts {
		n, err := strconv.Atoi(p)
		if err != nil || n < 0 {
			return nums, fmt.Errorf("bad component %q", p)
		}
		nums[i] = n
	}
	return nums, nil
}

// artifactPath assembles the artifact path (dir/<channel>/<platform>-<arch>/<fileName>),
// guaranteeing the result always stays inside dir (prevents .. traversal).
func (h *UpdateHandler) artifactPath(channel, platform, arch, fileName string) (string, error) {
	if !updateNameRe.MatchString(fileName) {
		return "", fmt.Errorf("unsafe file name")
	}
	// Defense in depth: on the publish path mime/multipart already normalizes
	// the file name to a basename (Part.FileName strips directory components,
	// so "../evil.exe" arrives as "evil.exe"); this check catches abnormal
	// records that bypass publish validation and land in the DB directly
	// (the download path rebuilds the path from the DB FileName).
	if filepath.Base(fileName) != fileName {
		return "", fmt.Errorf("path escaping artifact name")
	}
	rel := filepath.Join(channel, platform+"-"+arch, fileName)
	full := filepath.Join(h.dir, rel)
	if !strings.HasPrefix(full, filepath.Clean(h.dir)+string(os.PathSeparator)) {
		return "", fmt.Errorf("path escapes updates dir")
	}
	return full, nil
}

// HandlePublish publishes a new version (multipart form: file + version/channel/
// platform/arch/notes/mandatory)
// @Summary      Publish an auto-update release
// @Description  Admin uploads the installer artifact; the server measures sha256/size and stores the release;
//
//	a duplicate channel+platform+arch+version returns 409
//
// @Tags         update
// @Accept       multipart/form-data
// @Produce      json
// @Security     BearerAuth
// @Param        file       formData file   true  "installer artifact"
// @Param        version    formData string true  "x.y.z[-suffix]"
// @Param        channel    formData string true  "stable/beta/nightly"
// @Param        platform   formData string true  "windows/macos/linux"
// @Param        arch       formData string true  "amd64/arm64"
// @Param        notes      formData string false "release notes"
// @Param        mandatory  formData string false "true=mandatory update"
// @Success      201  {object}  object
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      409  {object}  ErrorResponse
// @Router       /api/v1/update/publish [post]
func (h *UpdateHandler) HandlePublish(c *gin.Context) {
	if err := c.Request.ParseMultipartForm(64 << 20); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "multipart form required"})
		return
	}

	channel := strings.TrimSpace(c.Request.FormValue("channel"))
	platform := strings.TrimSpace(c.Request.FormValue("platform"))
	arch := strings.TrimSpace(c.Request.FormValue("arch"))
	version := strings.TrimSpace(c.Request.FormValue("version"))
	notes := strings.TrimSpace(c.Request.FormValue("notes"))
	mandatory := strings.EqualFold(strings.TrimSpace(c.Request.FormValue("mandatory")), "true")

	if channel == "" || platform == "" || arch == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "channel/platform/arch required"})
		return
	}
	if !updateVersionRe.MatchString(version) {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "version must be x.y.z[-suffix]"})
		return
	}

	file, header, err := c.Request.FormFile("file")
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "file field required"})
		return
	}
	defer file.Close()

	_, username, _ := middleware.GetCurrentUser(c)
	// An existing channel+platform+arch+version is considered already published:
	// reject overwrites (the sha256 of a distributed artifact must match the DB
	// record; updates go out under a new version number)
	var existing models.UpdateRelease
	if err := h.db.Where("channel = ? AND platform = ? AND arch = ? AND version = ?",
		channel, platform, arch, version).First(&existing).Error; err == nil {
		c.JSON(http.StatusConflict, gin.H{"success": false, "error": "release already exists"})
		return
	}

	dstPath, err := h.artifactPath(channel, platform, arch, header.Filename)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid file name"})
		return
	}
	if err := os.MkdirAll(filepath.Dir(dstPath), 0755); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to prepare updates dir"})
		return
	}

	tmp, err := os.CreateTemp(filepath.Dir(dstPath), ".upload-*")
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to create temp file"})
		return
	}
	tmpName := tmp.Name()
	defer func() { _ = os.Remove(tmpName) }()

	hasher := sha256.New()
	size, err := io.Copy(io.MultiWriter(tmp, hasher), file)
	if err != nil {
		_ = tmp.Close()
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to write artifact"})
		return
	}
	if err := tmp.Close(); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to write artifact"})
		return
	}
	if err := os.Chmod(tmpName, 0644); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to chmod artifact"})
		return
	}
	if err := os.Rename(tmpName, dstPath); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to publish artifact"})
		return
	}

	release := models.UpdateRelease{
		Channel:   channel,
		Platform:  platform,
		Arch:      arch,
		Version:   version,
		FileName:  header.Filename,
		Size:      size,
		Sha256:    hex.EncodeToString(hasher.Sum(nil)),
		Notes:     notes,
		Mandatory: mandatory,
		CreatedBy: username,
	}
	if err := h.db.Create(&release).Error; err != nil {
		_ = os.Remove(dstPath)
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to save release"})
		return
	}

	WriteAuditLog(h.db, username, "update.publish", "update_release", map[string]any{
		"id":       release.ID,
		"channel":  channel,
		"platform": platform,
		"arch":     arch,
		"version":  version,
		"size":     size,
		"sha256":   release.Sha256,
		"ip":       c.ClientIP(),
	})

	c.JSON(http.StatusCreated, gin.H{
		"success": true,
		"id":      release.ID,
		"url":     "/api/v1/update/download/" + strconv.FormatUint(uint64(release.ID), 10),
		"sha256":  release.Sha256,
		"size":    size,
	})
}

// HandleLatest queries the latest manifest (channel/platform/arch are optional,
// defaulting to stable/windows/amd64)
// @Summary      Query the latest auto-update release
// @Description  Public read-only: returns the latest manifest (version/url/sha256/size/notes);
//
//	version comparison is done semantically in Go (not SQL lexicographic order)
//
// @Tags         update
// @Produce      json
// @Param        channel  query string false "defaults to stable"
// @Param        platform query string false "defaults to windows"
// @Param        arch    query string false "defaults to amd64"
// @Success      200  {object}  object
// @Failure      404  {object}  ErrorResponse
// @Router       /api/v1/update/latest [get]
func (h *UpdateHandler) HandleLatest(c *gin.Context) {
	channel := defaultStr(c.Query("channel"), "stable")
	platform := defaultStr(c.Query("platform"), "windows")
	arch := defaultStr(c.Query("arch"), "amd64")

	var releases []models.UpdateRelease
	if err := h.db.Where("channel = ? AND platform = ? AND arch = ?",
		channel, platform, arch).Find(&releases).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to query releases"})
		return
	}
	if len(releases) == 0 {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "no release for this target"})
		return
	}

	latest := &releases[0]
	for i := 1; i < len(releases); i++ {
		if compareUpdateVersions(releases[i].Version, latest.Version) > 0 {
			latest = &releases[i]
		}
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"manifest": gin.H{
			"version":     latest.Version,
			"url":         "/api/v1/update/download/" + strconv.FormatUint(uint64(latest.ID), 10),
			"sha256":      latest.Sha256,
			"size":        latest.Size,
			"notes":       latest.Notes,
			"mandatory":   latest.Mandatory,
			"publishedAt": latest.CreatedAt,
			// fileName lets the client save the file under the original upload
			// name (including its extension); the last url segment is a numeric
			// release ID with no extension, so using it directly would make the
			// downloaded artifact impossible to double-click and install.
			"fileName": latest.FileName,
		},
	})
}

// HandleDownload downloads an artifact (by ID)
// @Summary      Download an auto-update artifact
// @Description  Public read-only: returns the artifact file with an X-Release-Sha256 response header for client verification
// @Tags         update
// @Produce      octet-stream
// @Param        id   path int true  "release ID"
// @Success      200  {file}  binary
// @Failure      404  {object}  ErrorResponse
// @Router       /api/v1/update/download/{id} [get]
func (h *UpdateHandler) HandleDownload(c *gin.Context) {
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "release not found"})
		return
	}
	var release models.UpdateRelease
	if err := h.db.First(&release, id).Error; err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "release not found"})
		return
	}

	dstPath, err := h.artifactPath(release.Channel, release.Platform, release.Arch, release.FileName)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "invalid artifact path"})
		return
	}
	if _, err := os.Stat(dstPath); err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "artifact missing on disk"})
		return
	}
	c.Header("X-Release-Sha256", release.Sha256)
	c.File(dstPath)
}

// HandleList lists releases (admin, operations/audit)
// @Summary      List auto-update releases
// @Description  Admin: lists all release records (newest first)
// @Tags         update
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  object
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /api/v1/update/releases [get]
func (h *UpdateHandler) HandleList(c *gin.Context) {
	var releases []models.UpdateRelease
	if err := h.db.Order("created_at desc").Find(&releases).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to query releases"})
		return
	}
	if releases == nil {
		releases = []models.UpdateRelease{}
	}
	c.JSON(http.StatusOK, gin.H{"success": true, "releases": releases})
}

func defaultStr(v, def string) string {
	if strings.TrimSpace(v) == "" {
		return def
	}
	return strings.TrimSpace(v)
}
