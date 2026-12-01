#pragma once

#include <Windows.h>
#include <bcrypt.h>
#include <zstd/zstd.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace Crypt::Core
{
    inline constexpr size_t MaximumDataSize = 64u * 1024u * 1024u;
    inline constexpr size_t GcmNonceSize = 12;
    inline constexpr size_t GcmTagSize = 16;

    inline int Base64Digit(unsigned char c) noexcept
    {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    }

    inline bool Base64Decode(std::string_view input, std::string& output)
    {
        output.clear();
        if (input.size() % 4 != 0)
            return false;

        std::string decoded;
        decoded.reserve(input.size() / 4 * 3);
        for (size_t i = 0; i < input.size(); i += 4)
        {
            const int a = Base64Digit(static_cast<unsigned char>(input[i]));
            const int b = Base64Digit(static_cast<unsigned char>(input[i + 1]));
            const bool pad2 = input[i + 2] == '=';
            const bool pad3 = input[i + 3] == '=';
            const int c = pad2 ? 0 : Base64Digit(static_cast<unsigned char>(input[i + 2]));
            const int d = pad3 ? 0 : Base64Digit(static_cast<unsigned char>(input[i + 3]));
            if (a < 0 || b < 0 || c < 0 || d < 0 || (pad2 && !pad3))
                return false;
            if ((pad2 || pad3) && i + 4 != input.size())
                return false;

            if ((pad2 && (b & 15) != 0) || (!pad2 && pad3 && (c & 3) != 0))
                return false;

            const uint32_t value = (uint32_t(a) << 18) | (uint32_t(b) << 12) |
                (uint32_t(c) << 6) | uint32_t(d);
            decoded.push_back(static_cast<char>(value >> 16));
            if (!pad2) decoded.push_back(static_cast<char>(value >> 8));
            if (!pad3) decoded.push_back(static_cast<char>(value));
        }
        output.swap(decoded);
        return true;
    }

    class AesKey
    {
    public:
        BCRYPT_ALG_HANDLE Algorithm = nullptr;
        BCRYPT_KEY_HANDLE Key = nullptr;
        std::vector<unsigned char> Object;

        ~AesKey()
        {
            if (Key) BCryptDestroyKey(Key);
            if (!Object.empty()) SecureZeroMemory(Object.data(), Object.size());
            if (Algorithm) BCryptCloseAlgorithmProvider(Algorithm, 0);
        }

        AesKey() = default;
        AesKey(const AesKey&) = delete;
        AesKey& operator=(const AesKey&) = delete;

        bool Open(std::string_view key, const wchar_t* mode, std::string& error)
        {
            if (key.size() != 16 && key.size() != 24 && key.size() != 32)
            {
                error = "AES key must contain 16, 24 or 32 bytes";
                return false;
            }
            if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0)) ||
                !BCRYPT_SUCCESS(BCryptSetProperty(Algorithm, BCRYPT_CHAINING_MODE,
                    reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(mode)),
                    static_cast<ULONG>((wcslen(mode) + 1) * sizeof(wchar_t)), 0)))
            {
                error = "failed to initialize the Windows AES provider";
                return false;
            }
            ULONG size = 0, written = 0;
            if (!BCRYPT_SUCCESS(BCryptGetProperty(Algorithm, BCRYPT_OBJECT_LENGTH,
                    reinterpret_cast<PUCHAR>(&size), sizeof(size), &written, 0)) ||
                written != sizeof(size) || size == 0)
            {
                error = "failed to query the AES key object size";
                return false;
            }
            Object.resize(size);
            if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(Algorithm, &Key, Object.data(), size,
                    reinterpret_cast<PUCHAR>(const_cast<char*>(key.data())), static_cast<ULONG>(key.size()), 0)))
            {
                error = "failed to import the AES key";
                return false;
            }
            return true;
        }
    };

    inline bool AesEcb(std::string_view input, std::string_view key, bool encrypting,
        std::string& output, std::string& error, bool padding = true)
    {
        output.clear();
        error.clear();
        if (input.size() > MaximumDataSize + (encrypting ? 0 : 16) || (!encrypting && (input.empty() || input.size() % 16)) ||
            (!padding && input.size() % 16))
        {
            error = "invalid AES-ECB data length";
            return false;
        }
        AesKey aes;
        if (!aes.Open(key, BCRYPT_CHAIN_MODE_ECB, error)) return false;
        const ULONG flags = padding ? BCRYPT_BLOCK_PADDING : 0;
        const auto operation = encrypting ? BCryptEncrypt : BCryptDecrypt;
        unsigned char empty = 0;
        const auto source = input.empty() ? &empty : reinterpret_cast<PUCHAR>(const_cast<char*>(input.data()));
        ULONG required = 0;
        if (!BCRYPT_SUCCESS(operation(aes.Key,
                source, static_cast<ULONG>(input.size()),
                nullptr, nullptr, 0, nullptr, 0, &required, flags)))
        {
            error = "AES-ECB size query failed";
            return false;
        }
        std::string result((std::max)(size_t(required), size_t(1)), '\0');
        ULONG written = 0;
        if (!BCRYPT_SUCCESS(operation(aes.Key,
                source, static_cast<ULONG>(input.size()),
                nullptr, nullptr, 0, reinterpret_cast<PUCHAR>(result.data()), required, &written, flags)))
        {
            SecureZeroMemory(result.data(), result.size());
            error = encrypting ? "AES-ECB encryption failed" : "AES-ECB decryption failed (invalid key, ciphertext or padding)";
            return false;
        }
        result.resize(written);
        output.swap(result);
        return true;
    }

    inline bool AesGcm(std::string_view input, std::string_view key, std::string_view nonce,
        bool encrypting, std::string& output, std::string& error)
    {
        output.clear();
        error.clear();
        if (nonce.size() != GcmNonceSize || (!encrypting && input.size() < GcmTagSize))
        {
            error = "AES-GCM requires a 12-byte nonce and a 16-byte authentication tag";
            return false;
        }
        const size_t dataSize = encrypting ? input.size() : input.size() - GcmTagSize;
        if (dataSize > MaximumDataSize)
        {
            error = "AES-GCM data exceeds the 64 MiB limit";
            return false;
        }
        AesKey aes;
        if (!aes.Open(key, BCRYPT_CHAIN_MODE_GCM, error)) return false;
        std::array<unsigned char, GcmTagSize> tag{};
        if (!encrypting) memcpy(tag.data(), input.data() + dataSize, tag.size());
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
        BCRYPT_INIT_AUTH_MODE_INFO(auth);
        auth.pbNonce = reinterpret_cast<PUCHAR>(const_cast<char*>(nonce.data()));
        auth.cbNonce = static_cast<ULONG>(nonce.size());
        auth.pbTag = tag.data();
        auth.cbTag = static_cast<ULONG>(tag.size());

        std::string result((std::max)(dataSize, size_t(1)), '\0');
        ULONG written = 0;
        const auto operation = encrypting ? BCryptEncrypt : BCryptDecrypt;
        unsigned char empty = 0;
        const auto source = dataSize == 0 ? &empty : reinterpret_cast<PUCHAR>(const_cast<char*>(input.data()));
        if (!BCRYPT_SUCCESS(operation(aes.Key,
                source, static_cast<ULONG>(dataSize),
                &auth, nullptr, 0, reinterpret_cast<PUCHAR>(result.data()), static_cast<ULONG>(dataSize), &written, 0)) ||
            written != dataSize)
        {
            SecureZeroMemory(result.data(), result.size());
            error = encrypting ? "AES-GCM encryption failed" : "AES-GCM authentication failed";
            return false;
        }
        result.resize(written);
        if (encrypting) result.append(reinterpret_cast<const char*>(tag.data()), tag.size());
        output.swap(result);
        return true;
    }

    inline bool ZstdCompress(std::string_view input, int level, std::string& output, std::string& error)
    {
        output.clear();
        error.clear();
        if (input.size() > MaximumDataSize || level < ZSTD_minCLevel() || level > ZSTD_maxCLevel())
        {
            error = "invalid zstd compression level or input exceeds 64 MiB";
            return false;
        }
        std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> context(ZSTD_createCCtx(), ZSTD_freeCCtx);
        if (!context)
        {
            error = "failed to allocate a zstd compressor";
            return false;
        }
        size_t status = ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, level);
        if (!ZSTD_isError(status)) status = ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1);
        if (ZSTD_isError(status))
        {
            error = ZSTD_getErrorName(status);
            return false;
        }
        std::string compressed(ZSTD_compressBound(input.size()), '\0');
        const size_t size = ZSTD_compress2(context.get(), compressed.data(), compressed.size(), input.data(), input.size());
        if (ZSTD_isError(size))
        {
            error = ZSTD_getErrorName(size);
            return false;
        }
        compressed.resize(size);
        output.swap(compressed);
        return true;
    }

    inline bool ZstdDecompress(std::string_view input, size_t limit, std::string& output, std::string& error)
    {
        output.clear();
        error.clear();
        if (input.empty() || limit > MaximumDataSize || input.size() > ZSTD_compressBound(MaximumDataSize))
        {
            error = "invalid zstd frame or size limit exceeds 64 MiB";
            return false;
        }
        const size_t frameSize = ZSTD_findFrameCompressedSize(input.data(), input.size());
        if (ZSTD_isError(frameSize) || frameSize != input.size())
        {
            error = "invalid, truncated or trailing zstd data (one frame expected)";
            return false;
        }
        const unsigned long long declared = ZSTD_getFrameContentSize(input.data(), input.size());
        if (declared == ZSTD_CONTENTSIZE_ERROR || (declared != ZSTD_CONTENTSIZE_UNKNOWN && declared > limit))
        {
            error = "invalid zstd frame or decompressed data exceeds the size limit";
            return false;
        }
        std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context(ZSTD_createDCtx(), ZSTD_freeDCtx);
        if (!context)
        {
            error = "failed to allocate a zstd decompressor";
            return false;
        }
        const size_t configured = ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax, 26);
        if (ZSTD_isError(configured))
        {
            error = ZSTD_getErrorName(configured);
            return false;
        }
        std::vector<char> buffer(ZSTD_DStreamOutSize());
        std::string decompressed;
        if (declared != ZSTD_CONTENTSIZE_UNKNOWN) decompressed.reserve(static_cast<size_t>(declared));
        ZSTD_inBuffer source{input.data(), input.size(), 0};
        size_t remaining = 1;
        while (remaining != 0)
        {
            const size_t previous = source.pos;
            ZSTD_outBuffer destination{buffer.data(), buffer.size(), 0};
            remaining = ZSTD_decompressStream(context.get(), &destination, &source);
            if (ZSTD_isError(remaining))
            {
                error = ZSTD_getErrorName(remaining);
                return false;
            }
            if (destination.pos > limit - decompressed.size())
            {
                error = "zstd decompressed data exceeds the size limit";
                return false;
            }
            decompressed.append(buffer.data(), destination.pos);
            if (remaining != 0 && source.pos == previous && destination.pos == 0)
            {
                error = "truncated zstd frame";
                return false;
            }
        }
        if (source.pos != source.size || (declared != ZSTD_CONTENTSIZE_UNKNOWN && decompressed.size() != declared))
        {
            error = "zstd frame size mismatch";
            return false;
        }
        output.swap(decompressed);
        return true;
    }
}
