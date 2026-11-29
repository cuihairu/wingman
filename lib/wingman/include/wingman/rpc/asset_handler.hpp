#pragma once

#include "wingman/rpc/rpc_dispatcher.hpp"

#include <cstddef>
#include <string>

namespace wingman::rpc {

// Per-asset size cap: same basis as server-side assets.MaxAssetSize /
// scripts.MaxInlineScriptSize (with ample headroom under the 16MB frame
// protocol limit).
inline constexpr size_t kMaxAssetSize = 1 << 20;

// Asset sync handler (asset.sync): template images and other script
// companion files pushed by the Go server over the agent channel land in
// assetsDir (atomic write: temp file + rename); the response data carries
// the on-disk absolute path and byte count for script/trigger reference.
// The payload contract is in docs/protocols.md section ② Request table:
// {name, contentBase64, sha256?} — the name allowlist matches server-side
// assets.SanitizeName; when sha256 is supplied it is strictly verified
// (lowercase hex; mismatch is rejected).
void registerAssetHandlers(RpcDispatcher& dispatcher, const std::string& assetsDir);

} // namespace wingman::rpc
