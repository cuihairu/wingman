package security

import (
	"crypto/aes"
	"crypto/cipher"
	"crypto/pbkdf2"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
)

// Vault encryption primitives (the structure described in models/vault.go's header comment is implemented here).
// Pure functions, zero state: unlock residency and idle re-locking live in handlers/vault.go.

// VaultKDFIterations PBKDF2-HMAC-SHA256 iteration count (OWASP 2023
// recommends 600k for this combination). Run only once at unlock, so the unlock delay is acceptable.
const VaultKDFIterations = 600_000

// ErrVaultWrongPassword wrong master password / ciphertext tampering (GCM authentication failure; the two
// are indistinguishable under AEAD — deliberately so: no channel for an attacker to tell whether the salt was right)
var ErrVaultWrongPassword = errors.New("vault: wrong master password or corrupted data")

// VaultDeriveKey derives a KEK from the master password (PBKDF2-HMAC-SHA256).
func VaultDeriveKey(masterPassword, saltHex string, iterations int) ([]byte, error) {
	salt, err := hex.DecodeString(saltHex)
	if err != nil || len(salt) < 16 {
		return nil, fmt.Errorf("vault: bad kdf salt")
	}
	if iterations < 1 {
		return nil, fmt.Errorf("vault: bad kdf iterations")
	}
	return pbkdf2.Key(sha256.New, masterPassword, salt, iterations, 32)
}

// VaultGenerateSalt generates a new KDF salt (16 bytes, hex).
func VaultGenerateSalt() (string, error) {
	b := make([]byte, 16)
	if _, err := rand.Read(b); err != nil {
		return "", err
	}
	return hex.EncodeToString(b), nil
}

// VaultGenerateDEK generates a random 32-byte data encryption key.
func VaultGenerateDEK() ([]byte, error) {
	dek := make([]byte, 32)
	if _, err := rand.Read(dek); err != nil {
		return nil, err
	}
	return dek, nil
}

// vaultSeal AES-256-GCM encryption → hex(nonce‖ciphertext).
func vaultSeal(key []byte, plaintext []byte) (string, error) {
	block, err := aes.NewCipher(key)
	if err != nil {
		return "", err
	}
	gcm, err := cipher.NewGCM(block)
	if err != nil {
		return "", err
	}
	nonce := make([]byte, gcm.NonceSize())
	if _, err := rand.Read(nonce); err != nil {
		return "", err
	}
	out := gcm.Seal(nonce, nonce, plaintext, nil)
	return hex.EncodeToString(out), nil
}

// vaultOpen AES-256-GCM decryption of hex(nonce‖ciphertext). Authentication failures are uniformly mapped to
// ErrVaultWrongPassword (see that error's comment).
func vaultOpen(key []byte, sealedHex string) ([]byte, error) {
	raw, err := hex.DecodeString(sealedHex)
	if err != nil {
		return nil, ErrVaultWrongPassword
	}
	block, err := aes.NewCipher(key)
	if err != nil {
		return nil, err
	}
	gcm, err := cipher.NewGCM(block)
	if err != nil {
		return nil, err
	}
	if len(raw) < gcm.NonceSize() {
		return nil, ErrVaultWrongPassword
	}
	nonce, ct := raw[:gcm.NonceSize()], raw[gcm.NonceSize():]
	out, err := gcm.Open(nil, nonce, ct, nil)
	if err != nil {
		return nil, ErrVaultWrongPassword
	}
	return out, nil
}

// VaultWrapKey wraps a DEK with the KEK (the stored form).
func VaultWrapKey(kek []byte, dek []byte) (string, error) {
	return vaultSeal(kek, dek)
}

// VaultUnwrapKey unwraps a DEK; wrong master password → ErrVaultWrongPassword.
func VaultUnwrapKey(kek []byte, wrappedHex string) ([]byte, error) {
	return vaultOpen(kek, wrappedHex)
}

// VaultEncryptString encrypts a credential string with the DEK (the stored form).
func VaultEncryptString(dek []byte, plaintext string) (string, error) {
	return vaultSeal(dek, []byte(plaintext))
}

// VaultDecryptString decrypts a credential; any failure maps to ErrVaultWrongPassword.
func VaultDecryptString(dek []byte, sealedHex string) (string, error) {
	out, err := vaultOpen(dek, sealedHex)
	if err != nil {
		return "", err
	}
	return string(out), nil
}
