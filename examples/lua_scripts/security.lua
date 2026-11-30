-- Wingman security module example
-- Demonstrates anti-detection and protection features

local wingman = require("wingman")

print("=== Wingman Security Module Example ===\n")

-- 1. Anti-detection - random delay
print("1. Random delay (anti-detection)")
local delay = wingman.security.getRandomDelay()
print(string.format("Recommended delay: %d ms", delay))
print()

-- 2. Random offset (click jitter)
print("2. Random offset (simulating human operation)")
local offset = wingman.security.getRandomOffset()  -- returns array: offset[1]=x, offset[2]=y
print(string.format("X offset: %.2f, Y offset: %.2f", offset[1], offset[2]))
print()

-- 3. Anti-debug detection
print("3. Anti-debug detection")
local hasDebugger = wingman.security.isDebuggerPresent()
print(string.format("Debugger detection: %s", hasDebugger and "debugger found!" or "safe"))
print()

-- 4. Virtual machine detection
print("4. Virtual machine detection")
local inVM = wingman.security.isRunningInVM()
print(string.format("VM environment: %s", inVM and "running in a VM" or "physical machine"))
print()

-- 5. Integrity verification
print("5. Program integrity verification")
local integrity = wingman.security.verifyIntegrity()
print(string.format("Integrity: %s", integrity and "passed" or "failed"))
print()

-- 6. String hashing
print("6. String hashing")
local hash = wingman.security.hashString("Hello, Wingman!")
print(string.format("SHA256: %s", hash))
print()

-- 7. String encryption/decryption (crypto module AES-256-GCM)
print("7. String encryption (AES)")
local secret = "my_secret_key"
local message = "Sensitive data"
local encrypted = wingman.crypto.encryptAES(message, secret)
print(string.format("Plaintext: %s", message))
print(string.format("Encrypted: %s", encrypted))
local decrypted = wingman.crypto.decryptAES(encrypted, secret)
print(string.format("Decrypted: %s", decrypted))
print()

-- 8. Random string generation
print("8. Random string generation")
local randomStr = wingman.security.generateRandomString(16)
print(string.format("Random string: %s", randomStr))
print()

-- 9. Sensitive information filtering
print("9. Sensitive information filtering")
local log = "User logged in with password=secret123 and token=abc456"
local filtered = wingman.security.filterSensitive(log)
print(string.format("Original: %s", log))
print(string.format("Filtered: %s", filtered))
print()

-- 10. Practical usage example
print("10. Practical usage - safe mouse click")
print([[
    -- Get jittered coordinates
    local baseX, baseY = 100, 100
    local offset = wingman.security.getRandomOffset()
    local clickX, clickY = baseX + offset[1], baseY + offset[2]

    -- Add a random delay
    local delay = wingman.security.getRandomDelay()
    wingman.util.sleep(delay)

    -- Perform the click
    wingman.input.click(clickX, clickY)  -- left button is the default
]])
print()

print("=== Example finished ===")
print()
print("Notes:")
print("- Anti-detection features can help avoid detection by game anti-cheat systems")
print("- Hash functions can be used to verify file and data integrity")
print("- Encryption protects sensitive data inside scripts")
print("- Log filtering prevents sensitive information leaks")