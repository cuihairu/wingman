param(
    [string]$BuildDir = "build",
    [string]$Config = "Debug",
    [switch]$EnableTests,
    [switch]$EnablePython,
    [string]$VersionSuffix = "",
    # CMake platform architecture and vcpkg triplet (the agent matrix on ARM64 runners
    # uses `-Platform ARM64 -Triplet arm64-windows-static`; defaults match the existing x64)
    [string]$Platform = "x64",
    [string]$Triplet = "x64-windows-static",
    # VS generator: the windows-2022 image ships VS2022 (17); the windows-11-arm image
    # switched to VS2026 Enterprise 18 as of 2026-09 (runner-images#14602), where the VS17
    # generator reports "could not find any instance of Visual Studio" (vcpkg port builds
    # are unaffected since their detection does not pin the VS major version)
    [string]$Generator = "Visual Studio 17 2022"
)

$vcpkgRoot = $env:VCPKG_ROOT
if ([string]::IsNullOrWhiteSpace($vcpkgRoot)) {
    throw "VCPKG_ROOT is not set."
}

$overlayPorts = Join-Path (Get-Location).Path "vcpkg-ports"

$args = @(
    "-S", ".",
    "-B", $BuildDir,
    "-G", $Generator,
    "-A", $Platform,
    "-DCMAKE_TOOLCHAIN_FILE=$vcpkgRoot/scripts/buildsystems/vcpkg.cmake",
    "-DVCPKG_OVERLAY_PORTS=$overlayPorts",
    "-DVCPKG_TARGET_TRIPLET=$Triplet"
)

if ($Config) {
    $args += "-DCMAKE_BUILD_TYPE=$Config"
}

# Accumulate vcpkg manifest features into one array, avoiding multiple switches each
# writing VCPKG_MANIFEST_FEATURES and overwriting each other (e.g. -EnableTests and
# -EnablePython enabled at the same time).
$manifestFeatures = @()

if ($EnableTests) {
    $manifestFeatures += "tests"
    $args += @(
        "-DWINGMAN_BUILD_TESTS=ON",
        "-DBUILD_CORE_TESTS=ON",
        "-DBUILD_TRANSPORT_TESTS=ON"
    )
}

if ($EnablePython) {
    $manifestFeatures += "python"
    $args += "-DWINGMAN_ENABLE_PYTHON=ON"
    # Always use the vcpkg python3 port: the vcpkg toolchain's FindPython3 wrapper
    # locates include/lib/executable in the vcpkg install tree (static triplet, complete
    # debug libs, and headers have no bare #pragma comment(lib) auto-linking). Do not pass
    # system/managed CPython paths, otherwise release/debug libs mixed across sources
    # trigger LNK1104 or ABI mismatches.
}

if ($manifestFeatures.Count -gt 0) {
    $args += "-DVCPKG_MANIFEST_FEATURES=$($manifestFeatures -join ';')"
}

if (-not [string]::IsNullOrWhiteSpace($VersionSuffix)) {
    $args += "-DWINGMAN_VERSION_SUFFIX=$VersionSuffix"
}

& cmake @args
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
