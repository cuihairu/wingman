package rbac

import (
	"testing"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"gorm.io/gorm"
)

// newBenchUser creates an operator-role user in the db and returns its id
// (so the benchmark exercises the non-admin resolution path).
func newBenchUser(tb testing.TB, db *gorm.DB) uint {
	tb.Helper()
	u := models.User{Username: "bench_operator", Password: "x", Role: "operator", Active: true}
	if err := db.Create(&u).Error; err != nil {
		tb.Fatalf("create bench user: %v", err)
	}
	return u.ID
}

// BenchmarkUserPermissionCodes permission resolution for a non-admin user (multi-table DB
// join; the cost baseline when no request-level cache exists).
// The middleware's resolvePermissionCodes caches the result within a single request;
// this benchmark measures the raw resolution cost on a cache miss.
func BenchmarkUserPermissionCodes(b *testing.B) {
	db := newTestDB(b)
	uid := newBenchUser(b, db)
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if _, err := UserPermissionCodes(db, uid); err != nil {
			b.Fatalf("resolve: %v", err)
		}
	}
}

// BenchmarkHasPermission single-permission hit check (linear scan over the real permission-code set).
func BenchmarkHasPermission(b *testing.B) {
	db := newTestDB(b)
	uid := newBenchUser(b, db)
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if _, err := HasPermission(db, uid, "scripts:run"); err != nil {
			b.Fatalf("has permission: %v", err)
		}
	}
}

// BenchmarkAdminBypass admin-role short-circuit (should be markedly faster than the non-admin path).
func BenchmarkAdminBypass(b *testing.B) {
	db := newTestDB(b)
	u := models.User{Username: "bench_admin", Password: "x", Role: "admin", Active: true}
	if err := db.Create(&u).Error; err != nil {
		b.Fatalf("create admin: %v", err)
	}
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if _, err := UserPermissionCodes(db, u.ID); err != nil {
			b.Fatalf("admin resolve: %v", err)
		}
	}
}
