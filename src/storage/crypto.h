#pragma once
#include <string>
#include <string_view>

namespace zephyr::crypto {

// Encrypts a UTF-8 secret (e.g., API key) using Windows DPAPI bound to the current user.
// Returns a Base64-encoded blob prefixed with "dpapi:".
std::string protect_secret(std::string_view plaintext);

// Decrypts a string previously produced by protect_secret().
// If the input does not carry the "dpapi:" prefix, returns empty string for safety.
std::string unprotect_secret(std::string_view protected_value);

// Safely wipes a std::string's memory buffer before clearing.
void secure_clear(std::string& s);

} // namespace zephyr::crypto
