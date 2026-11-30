#pragma once

// Remote link configuration (moved down from apps/agent/config.hpp; the desktop
// runtime and the Android agent link the same source). The namespace stays
// wingman::runtime to match the existing callers and docs.

#include <string>

namespace wingman::runtime {

struct RemoteClientConfig {
    std::string serverIp = "127.0.0.1";
    int serverPort = 8888;
    int reconnectInterval = 5;      // seconds (backoff base)
    int maxReconnectInterval = 60;  // seconds (backoff cap)
    int heartbeatInterval = 30;     // seconds
    int connectTimeout = 10;        // seconds
    // Registration auth token ([remote] register_token; empty = not sent, server auth is off by default)
    std::string registerToken;
    // challenge-response registration auth ([remote] challenge_auth, A3-P2 §6.1;
// off by default = P1 plaintext-token compatibility mode). When enabled, registration
// carries challenge:true and the plaintext token never crosses the wire; the server
// completes verification by sending a nonce via auth.challenge. Older (P1) servers do
// not understand the challenge field and would reject the registration as if the token
// were missing, so this is an explicit opt-in.
    bool useChallengeAuth = false;
};

} // namespace wingman::runtime
