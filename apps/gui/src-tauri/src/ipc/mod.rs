pub mod client;

/// Cross-language integration tests for GUI↔Runtime local IPC (spawn a real C++ runtime subprocess, POSIX only).
#[cfg(all(test, unix))]
mod integration_tests;
