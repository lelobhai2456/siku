#include "storage/crypto.h"
#include <windows.h>
#include <wincrypt.h>
#include <vector>

namespace zephyr::crypto {

namespace {

constexpr const char* kPrefix = "dpapi:";
constexpr size_t kPrefixLen = 6;

std::string base64_encode(const BYTE* data, DWORD len) {
    if (!data || len == 0) return {};
    DWORD out_len = 0;
    if (!CryptBinaryToStringA(data, len, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &out_len)) {
        return {};
    }
    std::string out(out_len, '\0');
    if (!CryptBinaryToStringA(data, len, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data(), &out_len)) {
        return {};
    }
    out.resize(out_len);
    return out;
}

std::vector<BYTE> base64_decode(std::string_view b64) {
    if (b64.empty()) return {};
    DWORD out_len = 0;
    if (!CryptStringToBinaryA(b64.data(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, nullptr, &out_len, nullptr, nullptr)) {
        return {};
    }
    std::vector<BYTE> out(out_len);
    if (!CryptStringToBinaryA(b64.data(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, out.data(), &out_len, nullptr, nullptr)) {
        return {};
    }
    out.resize(out_len);
    return out;
}

} // namespace

std::string protect_secret(std::string_view plaintext) {
    if (plaintext.empty()) return {};
    DATA_BLOB in_blob{};
    in_blob.cbData = static_cast<DWORD>(plaintext.size());
    in_blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));

    DATA_BLOB out_blob{};
    if (!CryptProtectData(&in_blob, L"ZephyrAI API Key", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string encoded = kPrefix + base64_encode(out_blob.pbData, out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return encoded;
}

std::string unprotect_secret(std::string_view protected_value) {
    if (protected_value.size() <= kPrefixLen || protected_value.substr(0, kPrefixLen) != kPrefix) {
        return {};
    }
    std::vector<BYTE> raw = base64_decode(protected_value.substr(kPrefixLen));
    if (raw.empty()) return {};

    DATA_BLOB in_blob{};
    in_blob.cbData = static_cast<DWORD>(raw.size());
    in_blob.pbData = raw.data();

    DATA_BLOB out_blob{};
    if (!CryptUnprotectData(&in_blob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        SecureZeroMemory(raw.data(), raw.size());
        return {};
    }
    std::string result(reinterpret_cast<const char*>(out_blob.pbData), out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    SecureZeroMemory(raw.data(), raw.size());
    return result;
}

void secure_clear(std::string& s) {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

} // namespace zephyr::crypto
