#include "vitabru/firmware/sce_metadata.hpp"

#if defined(VITABRU_HAS_OPENSSL) && VITABRU_HAS_OPENSSL

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <vector>

namespace vitabru::firmware {
namespace {

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

[[nodiscard]] bool decrypt_cbc(
    const EVP_CIPHER* cipher,
    std::span<const std::uint8_t> ciphertext,
    const std::uint8_t* key,
    const std::uint8_t* iv,
    std::vector<std::uint8_t>& plaintext,
    std::string& error_message) {

    plaintext.clear();
    if (ciphertext.empty() || ciphertext.size() % 16U != 0U ||
        ciphertext.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        error_message = "AES-CBC input must be non-empty, block aligned and fit OpenSSL's length type";
        return false;
    }

    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!context) {
        error_message = "OpenSSL could not allocate an AES-CBC context";
        return false;
    }

    if (EVP_DecryptInit_ex(context.get(), cipher, nullptr, key, iv) != 1 ||
        EVP_CIPHER_CTX_set_padding(context.get(), 0) != 1) {
        error_message = "OpenSSL could not initialize no-padding AES-CBC";
        return false;
    }

    plaintext.resize(ciphertext.size() + 16U);
    int first_length = 0;
    int final_length = 0;
    if (EVP_DecryptUpdate(
            context.get(), plaintext.data(), &first_length,
            ciphertext.data(), static_cast<int>(ciphertext.size())) != 1 ||
        EVP_DecryptFinal_ex(context.get(), plaintext.data() + first_length,
                            &final_length) != 1) {
        plaintext.clear();
        error_message = "OpenSSL AES-CBC decryption failed";
        return false;
    }

    const std::size_t output_size =
        static_cast<std::size_t>(first_length + final_length);
    if (output_size != ciphertext.size()) {
        plaintext.clear();
        error_message = "OpenSSL AES-CBC produced an unexpected plaintext length";
        return false;
    }
    plaintext.resize(output_size);
    return true;
}

} // namespace

bool OpenSslSceCryptoBackend::decrypt_aes256_cbc_no_padding(
    std::span<const std::uint8_t> ciphertext,
    std::span<const std::uint8_t, 32U> key,
    std::span<const std::uint8_t, 16U> iv,
    std::vector<std::uint8_t>& plaintext,
    std::string& error_message) const {
    return decrypt_cbc(EVP_aes_256_cbc(), ciphertext, key.data(), iv.data(),
                       plaintext, error_message);
}

bool OpenSslSceCryptoBackend::decrypt_aes128_cbc_no_padding(
    std::span<const std::uint8_t> ciphertext,
    std::span<const std::uint8_t, 16U> key,
    std::span<const std::uint8_t, 16U> iv,
    std::vector<std::uint8_t>& plaintext,
    std::string& error_message) const {
    return decrypt_cbc(EVP_aes_128_cbc(), ciphertext, key.data(), iv.data(),
                       plaintext, error_message);
}

bool OpenSslSceCryptoBackend::decrypt_aes128_ctr_stream(
    std::istream& ciphertext,
    std::uint64_t input_size,
    std::span<const std::uint8_t, 16U> key,
    std::span<const std::uint8_t, 16U> iv,
    std::ostream& plaintext,
    std::string& error_message) const {

    if (input_size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        error_message = "AES-CTR segment exceeds the host stream-size limit";
        return false;
    }

    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!context) {
        error_message = "OpenSSL could not allocate an AES-CTR context";
        return false;
    }
    if (EVP_DecryptInit_ex(context.get(), EVP_aes_128_ctr(), nullptr,
                           key.data(), iv.data()) != 1) {
        error_message = "OpenSSL could not initialize AES-128-CTR";
        return false;
    }

    constexpr std::size_t kChunkSize = 64U * 1024U;
    std::array<std::uint8_t, kChunkSize> input_buffer{};
    std::array<std::uint8_t, kChunkSize + EVP_MAX_BLOCK_LENGTH> output_buffer{};
    std::uint64_t remaining = input_size;

    while (remaining > 0U) {
        const auto count = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, input_buffer.size()));
        if (!ciphertext.read(reinterpret_cast<char*>(input_buffer.data()),
                             static_cast<std::streamsize>(count))) {
            error_message = "AES-CTR ciphertext is truncated";
            return false;
        }

        int output_length = 0;
        if (EVP_DecryptUpdate(context.get(), output_buffer.data(), &output_length,
                              input_buffer.data(), static_cast<int>(count)) != 1) {
            error_message = "OpenSSL AES-128-CTR segment decryption failed";
            return false;
        }
        if (output_length < 0 ||
            static_cast<std::size_t>(output_length) > output_buffer.size()) {
            error_message = "OpenSSL AES-128-CTR returned an invalid output length";
            return false;
        }
        if (output_length > 0) {
            plaintext.write(reinterpret_cast<const char*>(output_buffer.data()),
                            static_cast<std::streamsize>(output_length));
            if (!plaintext.good()) {
                error_message = "AES-CTR plaintext output stream rejected data";
                return false;
            }
        }
        remaining -= count;
    }

    std::array<std::uint8_t, EVP_MAX_BLOCK_LENGTH> final_buffer{};
    int final_length = 0;
    if (EVP_DecryptFinal_ex(context.get(), final_buffer.data(), &final_length) != 1 ||
        final_length != 0) {
        error_message = "OpenSSL AES-128-CTR finalization failed";
        return false;
    }
    return plaintext.good();
}

} // namespace vitabru::firmware

#endif
