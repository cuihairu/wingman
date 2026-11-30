#include "wingman/script/iscript_engine.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace wingman {
namespace script {
namespace modules {

namespace fs = std::filesystem;

namespace {

// readFileBytes reads the whole file into a string (binary-safe), returning
// false on failure. The fs::path fstream overload opens via wide characters
// internally on MSVC, so non-ASCII paths are as safe as with _wfopen, and the
// common layer stays free of platform macros (P0 boundary guard discipline).
bool readFileBytes(const fs::path& path, std::string& out) {
	std::error_code ec;
	if (!fs::is_regular_file(path, ec)) {
		return false;
	}
	std::ifstream f(path, std::ios::binary);
	if (!f) {
		return false;
	}
	char buf[64 * 1024];
	while (f.good()) {
		f.read(buf, sizeof(buf));
		out.append(buf, static_cast<size_t>(f.gcount()));
	}
	// Reaching EOF sets failbit (normal); bad() alone signals unrecoverable IO error
	return !f.bad();
}

// writeFileBytes writes the whole buffer (append=false truncates / true appends), returning false on failure.
bool writeFileBytes(const fs::path& path, const std::string& content, bool append) {
	const auto mode = std::ios::binary | (append ? std::ios::app : std::ios::trunc);
	std::ofstream f(path, mode);
	if (!f) {
		return false;
	}
	if (!content.empty()) {
		f.write(content.data(), static_cast<std::streamsize>(content.size()));
		if (!f) {
			return false;
		}
	}
	f.flush();
	return f.good();
}

} // namespace

// file module (todo 2026-10-04 P1-4: common file IO utilities).
// A real implementation based on std::filesystem (not a stub): all system-call
// exceptions are swallowed and converted to null/false returns, never thrown
// into the script engine. The filewatcher module provides change monitoring.
ModuleDescriptor createFileModule() {
	ModuleDescriptor mod;
	mod.name = "file";

	// read(path) -> string | nil
	mod.functions.push_back({"read", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::null();
		}
		std::string out;
		if (!readFileBytes(fs::path(args[0].asString()), out)) {
			return ScriptValue::null();
		}
		return ScriptValue::fromString(std::move(out));
	}, "path:string -> string|nil"});

	// write(path, content) -> boolean (truncating; parent dirs are not created automatically, use mkdir)
	mod.functions.push_back({"write", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 2 || !args[0].isString() || !args[1].isString()) {
			return ScriptValue::fromBool(false);
		}
		return ScriptValue::fromBool(
			writeFileBytes(fs::path(args[0].asString()), args[1].asString(), false));
	}, "path:string, content:string -> boolean"});

	// append(path, content) -> boolean
	mod.functions.push_back({"append", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 2 || !args[0].isString() || !args[1].isString()) {
			return ScriptValue::fromBool(false);
		}
		return ScriptValue::fromBool(
			writeFileBytes(fs::path(args[0].asString()), args[1].asString(), true));
	}, "path:string, content:string -> boolean"});

	// exists(path) -> boolean
	mod.functions.push_back({"exists", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::error_code ec;
		return ScriptValue::fromBool(fs::exists(fs::path(args[0].asString()), ec));
	}, "path:string -> boolean"});

	// isFile(path) -> boolean
	mod.functions.push_back({"isFile", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::error_code ec;
		return ScriptValue::fromBool(fs::is_regular_file(fs::path(args[0].asString()), ec));
	}, "path:string -> boolean"});

	// isDir(path) -> boolean
	mod.functions.push_back({"isDir", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::error_code ec;
		return ScriptValue::fromBool(fs::is_directory(fs::path(args[0].asString()), ec));
	}, "path:string -> boolean"});

	// size(path) -> int | nil (nil when missing; 0 is a valid size)
	mod.functions.push_back({"size", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::null();
		}
		std::error_code ec;
		const auto sz = fs::file_size(fs::path(args[0].asString()), ec);
		if (ec) {
			return ScriptValue::null();
		}
		return ScriptValue::fromInt(static_cast<int64_t>(sz));
	}, "path:string -> int|nil"});

	// move(src, dst) -> boolean (rename first, fall back to copy+remove across filesystems)
	mod.functions.push_back({"move", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 2 || !args[0].isString() || !args[1].isString()) {
			return ScriptValue::fromBool(false);
		}
		const fs::path src(args[0].asString());
		const fs::path dst(args[1].asString());
		std::error_code ec;
		fs::rename(src, dst, ec);
		if (!ec) {
			return ScriptValue::fromBool(true);
		}
		// rename failed across devices (EXDEV etc.): copy with overwrite + recursively remove the source
		fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
		if (ec) {
			return ScriptValue::fromBool(false);
		}
		fs::remove_all(src, ec);
		return ScriptValue::fromBool(!ec);
	}, "src:string, dst:string -> boolean"});

	// copy(src, dst) -> boolean (overwrite existing destination; recurse into directories)
	mod.functions.push_back({"copy", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 2 || !args[0].isString() || !args[1].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::error_code ec;
		fs::copy(fs::path(args[0].asString()), fs::path(args[1].asString()),
			fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
		return ScriptValue::fromBool(!ec);
	}, "src:string, dst:string -> boolean"});

	// remove(path) -> boolean (files or empty directories only; use removeAll for recursive removal)
	mod.functions.push_back({"remove", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::error_code ec;
		const bool ok = fs::remove(fs::path(args[0].asString()), ec);
		return ScriptValue::fromBool(!ec && ok);
	}, "path:string -> boolean"});

	// removeAll(path) -> boolean (recursive; idempotent — returns true even if the path is missing)
	mod.functions.push_back({"removeAll", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::error_code ec;
		const bool ok = fs::remove_all(fs::path(args[0].asString()), ec) > 0;
		return ScriptValue::fromBool(!ec && (ok || !fs::exists(fs::path(args[0].asString()))));
	}, "path:string -> boolean"});

	// mkdir(path) -> boolean (recursive creation; returns true if it already exists)
	mod.functions.push_back({"mkdir", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		const fs::path p(args[0].asString());
		std::error_code ec;
		if (fs::exists(p, ec)) {
			return ScriptValue::fromBool(!ec);
		}
		fs::create_directories(p, ec);
		return ScriptValue::fromBool(!ec);
	}, "path:string -> boolean"});

	// listDir(path) -> string[] | nil (entry names only, sorted; excludes "." and "..")
	mod.functions.push_back({"listDir", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::null();
		}
		const fs::path dir(args[0].asString());
		std::error_code ec;
		if (!fs::is_directory(dir, ec)) {
			return ScriptValue::null();
		}
		std::vector<std::string> names;
		for (const auto& entry : fs::directory_iterator(dir, ec)) {
			names.push_back(entry.path().filename().string());
		}
		if (ec) {
			return ScriptValue::null();
		}
		std::sort(names.begin(), names.end());
		std::vector<ScriptValue> arr;
		arr.reserve(names.size());
		for (auto& n : names) {
			arr.push_back(ScriptValue::fromString(std::move(n)));
		}
		return ScriptValue::fromArray(std::move(arr));
	}, "path:string -> string[]|nil"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
