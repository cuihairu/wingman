// Contract tests for scripts/android-restricted-settings.sh (driven by a fake adb).
//
// The script is the manual entry point for one-time deploy-time pre-authorization; without
// contract tests there is no regression guard: if a change misjudges "no device (environment
// not ready)" as FAIL, breaks the appops value parsing, or forgets to re-check allow
// idempotency, it would only surface when someone runs it on a real device -- a real
// device + USB debugging setup that is simply not available day to day.
//
// Here a **fake adb** (driven by state files) exercises every path of the script without
// touching a real device:
//   - no adb / no authorized device -> SKIP(2) (environment not ready; never conflated
//     with "check failed")
//   - API < 33                       -> PASS(0) (restricted-settings constraint not applicable)
//   - package not installed          -> FAIL(1) (deploy precondition unmet; actionable)
//   - not pre-authorized / pre-authorized -> FAIL(1) / PASS(0)
//   - allow idempotency + issued command shape, check flips to FAIL after revoke, status output
//
// The fake adb's shell subcommand output carries CRLF (matching real adb's pty line endings)
// while get-state, a host-side command, emits LF only -- so the script's `tr -d '\r'` is
// genuinely exercised rather than being a no-op.

package integration

import (
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func androidScriptPath(t *testing.T) string {
	t.Helper()
	return filepath.Join(repoRoot(t), "scripts", "android-restricted-settings.sh")
}

// runAndroidScript runs android-restricted-settings.sh under a sanitized PATH (no adb,
// deterministically hitting the SKIP branch); a PATH= entry in extraEnv overrides the
// sanitized PATH to inject the fake adb.
func runAndroidScript(t *testing.T, env []string, args ...string) scriptRun {
	t.Helper()
	path := noEnginePATH(t)
	cmd := exec.Command("bash", append([]string{androidScriptPath(t)}, args...)...)
	cmd.Dir = repoRoot(t)
	cmd.Env = append([]string{
		"PATH=" + path,
		"HOME=" + os.Getenv("HOME"),
	}, env...)
	var out, errBuf strings.Builder
	cmd.Stdout = &out
	cmd.Stderr = &errBuf
	err := cmd.Run()
	code := 0
	if err != nil {
		if ee, ok := err.(*exec.ExitError); ok {
			code = ee.ExitCode()
		} else {
			t.Fatalf("run android script: %v", err)
		}
	}
	return scriptRun{code: code, stdout: out.String(), stderr: errBuf.String()}
}

// fakeAdbState describes the fake device state: device present, installed package name
// (empty = not installed), API level, current ACCESS_RESTRICTED_SETTINGS value.
type fakeAdbState struct {
	device       bool
	installedPkg string
	sdk          string
	appops       string
}

// fakeAdbEnv builds a PATH directory containing the fake adb (layered over sanitized
// coreutils) plus a state-file directory. Returns the env for injection and the state
// directory (its calls file records each adb invocation's args, for assertions).
func fakeAdbEnv(t *testing.T, st fakeAdbState) (env []string, dir string) {
	t.Helper()
	bin := t.TempDir()
	linkCoreutils(t, bin)
	dir = t.TempDir()
	writeFile := func(name, content string) {
		if err := os.WriteFile(filepath.Join(dir, name), []byte(content), 0o644); err != nil {
			t.Fatalf("write fake adb state %s: %v", name, err)
		}
	}
	if st.device {
		writeFile("device", "ok")
	}
	if st.installedPkg != "" {
		writeFile("installed_pkg", st.installedPkg)
	}
	if st.sdk != "" {
		writeFile("sdk", st.sdk)
	}
	if st.appops != "" {
		writeFile("appops", st.appops)
	}
	// Argument shapes mirror the script's call sites: get-state / shell pm path PKG /
	// shell getprop ro.build.version.sdk / shell appops {get,set} PKG OP [MODE]
	fake := "#!/usr/bin/env bash\n" +
		"dir=\"${FAKE_ADB_DIR:?FAKE_ADB_DIR not set}\"\n" +
		"printf '%s\\n' \"$*\" >> \"$dir/calls\"\n" +
		"read_file() { if [[ -f \"$dir/$1\" ]]; then cat \"$dir/$1\"; fi }\n" +
		"case \"$1\" in\n" +
		"  get-state)\n" +
		"    if [[ \"$(read_file device)\" == \"ok\" ]]; then echo device; exit 0; fi\n" +
		"    echo 'error: no devices/emulators found' >&2\n" +
		"    exit 1\n" +
		"    ;;\n" +
		"  shell)\n" +
		"    case \"$2\" in\n" +
		"      getprop)\n" +
		"        if [[ \"$3\" == ro.build.version.sdk ]]; then printf '%s\\r\\n' \"$(read_file sdk)\"; fi\n" +
		"        exit 0\n" +
		"        ;;\n" +
		"      pm)\n" +
		"        if [[ \"$(read_file installed_pkg)\" != \"\" && \"$(read_file installed_pkg)\" == \"$4\" ]]; then\n" +
		"          printf 'package:/data/app/~~fake/%s-y/base.apk\\r\\n' \"$4\"\n" +
		"          exit 0\n" +
		"        fi\n" +
		"        exit 1\n" +
		"        ;;\n" +
		"      appops)\n" +
		"        if [[ \"$3\" == get ]]; then\n" +
		"          printf 'ACCESS_RESTRICTED_SETTINGS: %s\\r\\n' \"$(read_file appops)\"\n" +
		"        else\n" +
		"          printf '%s' \"${6:-default}\" > \"$dir/appops\"\n" +
		"        fi\n" +
		"        exit 0\n" +
		"        ;;\n" +
		"    esac\n" +
		"    ;;\n" +
		"esac\n" +
		"exit 0\n"
	if err := os.WriteFile(filepath.Join(bin, "adb"), []byte(fake), 0o755); err != nil {
		t.Fatalf("write fake adb: %v", err)
	}
	return []string{"PATH=" + bin, "FAKE_ADB_DIR=" + dir}, dir
}

// fakeAdbCalls reads the fake adb's invocation log.
func fakeAdbCalls(t *testing.T, dir string) []string {
	t.Helper()
	raw, err := os.ReadFile(filepath.Join(dir, "calls"))
	if err != nil {
		t.Fatalf("read calls: %v", err)
	}
	return strings.Split(strings.TrimRight(string(raw), "\n"), "\n")
}

const androidDefaultPkg = "com.wingman.agent"

// TestAndroidRestrictedScriptSkipsWithoutAdb is one of the three states: no adb counts as
// "environment not ready" -> SKIP(2), and the alternate path for missing adb (manual allow
// in the guide) must be given; a bare error is not enough.
func TestAndroidRestrictedScriptSkipsWithoutAdb(t *testing.T) {
	for _, action := range []string{"check", "allow", "revoke", "status"} {
		t.Run(action, func(t *testing.T) {
			got := runAndroidScript(t, nil, action)
			if got.code != 2 {
				t.Fatalf("%s: exit=%d want 2 (SKIP)\n%s", action, got.code, got.output())
			}
			if !strings.Contains(got.output(), "SKIP") {
				t.Errorf("%s: missing SKIP marker:\n%s", action, got.output())
			}
			if !strings.Contains(got.output(), "docs/guides/android-restricted-settings.md") {
				t.Errorf("%s: missing manual-path guidance for the no-adb case:\n%s", action, got.output())
			}
		})
	}
}

// TestAndroidRestrictedScriptSkipsWithoutDevice: adb present but no authorized device is
// likewise SKIP(2) -- "did not run" is not a failure; all four actions share require_device
// and pass together.
func TestAndroidRestrictedScriptSkipsWithoutDevice(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: false, sdk: "34"})
	for _, action := range []string{"check", "allow", "revoke", "status"} {
		t.Run(action, func(t *testing.T) {
			got := runAndroidScript(t, env, action)
			if got.code != 2 {
				t.Fatalf("%s: exit=%d want 2 (SKIP)\n%s", action, got.code, got.output())
			}
			if !strings.Contains(got.output(), "no authorized device") {
				t.Errorf("%s: should state that the device is missing rather than the check failing:\n%s", action, got.output())
			}
		})
	}
}

// TestAndroidRestrictedCheckPassesBelowApi33: devices below API 33 are not subject to the
// restricted-settings constraint; check should PASS outright -- otherwise Android 12- gets
// a misleading FAIL.
func TestAndroidRestrictedCheckPassesBelowApi33(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: androidDefaultPkg, sdk: "31", appops: "default"})
	got := runAndroidScript(t, env, "check")
	if got.code != 0 {
		t.Fatalf("exit=%d want 0\n%s", got.code, got.output())
	}
	if !strings.Contains(got.output(), "31") || !strings.Contains(got.output(), "not subject to restricted settings") {
		t.Errorf("should report API 31 as not subject to restricted settings:\n%s", got.output())
	}
}

// TestAndroidRestrictedCheckFailsWhenPackageMissing: package not installed means the deploy
// precondition is unmet -> FAIL(1), and the message must be actionable (install the APK first).
func TestAndroidRestrictedCheckFailsWhenPackageMissing(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: true, sdk: "34"})
	got := runAndroidScript(t, env, "check")
	if got.code != 1 {
		t.Fatalf("exit=%d want 1\n%s", got.code, got.output())
	}
	if !strings.Contains(got.output(), "not installed") || !strings.Contains(got.output(), androidDefaultPkg) {
		t.Errorf("should report the package as not installed and include the package name:\n%s", got.output())
	}
}

// TestAndroidRestrictedCheckFailsWhenNotPreauthorized: on Android 13+ a missing
// pre-authorization is a real failure -> FAIL(1), with remediation guidance (allow
// subcommand / manual allow).
func TestAndroidRestrictedCheckFailsWhenNotPreauthorized(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: androidDefaultPkg, sdk: "34", appops: "default"})
	got := runAndroidScript(t, env, "check")
	if got.code != 1 {
		t.Fatalf("exit=%d want 1\n%s", got.code, got.output())
	}
	if !strings.Contains(got.output(), "FAIL") {
		t.Errorf("missing FAIL marker:\n%s", got.output())
	}
	if !strings.Contains(got.output(), "android-restricted-settings.sh allow") ||
		!strings.Contains(got.output(), "allow manually") {
		t.Errorf("should give both the script fix and the manual path:\n%s", got.output())
	}
}

// TestAndroidRestrictedCheckPassesWhenAllowed: pre-authorized (allow) -> PASS(0).
func TestAndroidRestrictedCheckPassesWhenAllowed(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: androidDefaultPkg, sdk: "34", appops: "allow"})
	got := runAndroidScript(t, env, "check")
	if got.code != 0 {
		t.Fatalf("exit=%d want 0\n%s", got.code, got.output())
	}
	if !strings.Contains(got.output(), "PASS") {
		t.Errorf("missing PASS marker:\n%s", got.output())
	}
}

// TestAndroidRestrictedAllowIsIdempotent: allow must issue the correct appops command, PASS
// after re-checking, and still PASS when run again (idempotency).
func TestAndroidRestrictedAllowIsIdempotent(t *testing.T) {
	env, dir := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: androidDefaultPkg, sdk: "34", appops: "default"})
	got := runAndroidScript(t, env, "allow")
	if got.code != 0 {
		t.Fatalf("allow: exit=%d want 0\n%s", got.code, got.output())
	}
	want := "shell appops set " + androidDefaultPkg + " ACCESS_RESTRICTED_SETTINGS allow"
	found := false
	for _, call := range fakeAdbCalls(t, dir) {
		if call == want {
			found = true
		}
	}
	if !found {
		t.Errorf("adb calls missing %q:\n%v", want, fakeAdbCalls(t, dir))
	}
	// Idempotency: allowing an already-allowed device still PASSes
	if got := runAndroidScript(t, env, "allow"); got.code != 0 {
		t.Fatalf("allow (idempotent second run): exit=%d want 0\n%s", got.code, got.output())
	}
	// check should also PASS once re-checked (the state file was updated by the fake adb's set)
	if got := runAndroidScript(t, env, "check"); got.code != 0 {
		t.Fatalf("check after allow: exit=%d want 0\n%s", got.code, got.output())
	}
}

// TestAndroidRestrictedAllowHonorsPackageOverride: WINGMAN_ANDROID_PKG must thread through
// every adb command (multi-package-name deployment scenario).
func TestAndroidRestrictedAllowHonorsPackageOverride(t *testing.T) {
	const other = "com.example.wingman2"
	env, dir := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: other, sdk: "34", appops: "default"})
	got := runAndroidScript(t, append(env, "WINGMAN_ANDROID_PKG="+other), "allow")
	if got.code != 0 {
		t.Fatalf("exit=%d want 0\n%s", got.code, got.output())
	}
	want := "shell appops set " + other + " ACCESS_RESTRICTED_SETTINGS allow"
	found := false
	for _, call := range fakeAdbCalls(t, dir) {
		if call == want {
			found = true
		}
	}
	if !found {
		t.Errorf("adb calls missing %q:\n%v", want, fakeAdbCalls(t, dir))
	}
}

// TestAndroidRestrictedRevokeThenCheckFails: after revoke restores default, check must flip
// back to FAIL -- proving revoke actually changed device state instead of PASSing vacuously.
func TestAndroidRestrictedRevokeThenCheckFails(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: androidDefaultPkg, sdk: "34", appops: "allow"})
	if got := runAndroidScript(t, env, "revoke"); got.code != 0 {
		t.Fatalf("revoke: exit=%d want 0\n%s", got.code, got.output())
	}
	got := runAndroidScript(t, env, "check")
	if got.code != 1 {
		t.Fatalf("check after revoke: exit=%d want 1\n%s", got.code, got.output())
	}
	if !strings.Contains(got.output(), "FAIL") {
		t.Errorf("check should FAIL after revoke:\n%s", got.output())
	}
}

// TestAndroidRestrictedStatusPrintsState: status prints package/API/restricted-settings
// without judging (exit 0); with no device it SKIPs(2) like the other actions.
func TestAndroidRestrictedStatusPrintsState(t *testing.T) {
	env, _ := fakeAdbEnv(t, fakeAdbState{device: true, installedPkg: androidDefaultPkg, sdk: "34", appops: "allow"})
	got := runAndroidScript(t, env, "status")
	if got.code != 0 {
		t.Fatalf("exit=%d want 0\n%s", got.code, got.output())
	}
	for _, want := range []string{androidDefaultPkg, "API level", "34", "allow"} {
		if !strings.Contains(got.output(), want) {
			t.Errorf("status missing %q:\n%s", want, got.output())
		}
	}
}

// TestAndroidRestrictedScriptUsage: unknown subcommand -> exit 2 with usage listing the four
// subcommands; --help is an explicit help request -> exit 0.
func TestAndroidRestrictedScriptUsage(t *testing.T) {
	got := runAndroidScript(t, nil, "frobnicate")
	if got.code != 2 {
		t.Fatalf("exit=%d want 2\n%s", got.code, got.output())
	}
	if !strings.Contains(got.output(), "unknown subcommand") {
		t.Errorf("should report an unknown subcommand:\n%s", got.output())
	}
	for _, sub := range []string{"check", "allow", "revoke", "status"} {
		if !strings.Contains(got.output(), sub) {
			t.Errorf("usage does not list %s:\n%s", sub, got.output())
		}
	}
	if got := runAndroidScript(t, nil, "--help"); got.code != 0 {
		t.Fatalf("--help exit=%d want 0\n%s", got.code, got.output())
	} else if !strings.Contains(got.output(), "android-restricted-settings.sh") {
		t.Errorf("--help should echo usage:\n%s", got.output())
	}
}
