#include "crypt.hpp"

#include <Engine/environment/env.hpp>

#include <algorithm>
#include <string>
#include <vector>
#include <cstdint>

#include <ltable.h>
#include <lapi.h>
#include <Windows.h>
#include <wincrypt.h>

#include "Sha3.hpp"
#include "crypt_core.hpp"

#pragma comment(lib, "Advapi32.lib")

namespace sha_detail {
    static const uint64_t K384[80] = {
        0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
        0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
        0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
        0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL,
    };
    inline uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }
    inline uint64_t ch(uint64_t e, uint64_t f, uint64_t g) { return (e & f) ^ (~e & g); }
    inline uint64_t maj(uint64_t a, uint64_t b, uint64_t c) { return (a & b) ^ (a & c) ^ (b & c); }
    inline uint64_t s0(uint64_t a) { return rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39); }
    inline uint64_t s1(uint64_t e) { return rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41); }
    inline uint64_t o0(uint64_t w) { return rotr64(w, 1) ^ rotr64(w, 8) ^ (w >> 7); }
    inline uint64_t o1(uint64_t w) { return rotr64(w, 19) ^ rotr64(w, 61) ^ (w >> 6); }
}

inline std::string sha384(const std::string& msg) {
    using namespace sha_detail;
    uint64_t h[8] = {
        0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,
        0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL,
    };

    uint64_t bitlen = (uint64_t)msg.size() * 8;
    std::vector<uint8_t> data(msg.begin(), msg.end());
    data.push_back(0x80);
    while (data.size() % 128 != 112) data.push_back(0x00);
    for (int i = 7; i >= 0; --i) data.push_back(0);
    for (int i = 7; i >= 0; --i) data.push_back((uint8_t)(bitlen >> (i * 8)));

    for (size_t chunk = 0; chunk < data.size(); chunk += 128) {
        uint64_t w[80] = {};
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int j = 0; j < 8; ++j)
                w[i] = (w[i] << 8) | data[chunk + i * 8 + j];
        }
        for (int i = 16; i < 80; ++i)
            w[i] = o1(w[i - 2]) + w[i - 7] + o0(w[i - 15]) + w[i - 16];

        uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 80; ++i) {
            uint64_t t1 = hh + s1(e) + ch(e, f, g) + K384[i] + w[i];
            uint64_t t2 = s0(a) + maj(a, b, c);
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    char buf[97];
    snprintf(buf, sizeof(buf),
        "%016llx%016llx%016llx%016llx%016llx%016llx",
        (unsigned long long)h[0], (unsigned long long)h[1], (unsigned long long)h[2],
        (unsigned long long)h[3], (unsigned long long)h[4], (unsigned long long)h[5]);
    return std::string(buf);
}

namespace Crypt
{
    inline bool random_bytes(std::string& out, size_t size)
    {
        out.resize(size);
        HCRYPTPROV provider = 0;
        if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
            return false;
        const BOOL ok = CryptGenRandom(provider, static_cast<DWORD>(size),
            reinterpret_cast<BYTE*>(out.data()));
        CryptReleaseContext(provider, 0);
        return ok != FALSE;
    }

    inline bool cryptoapi_hash(ALG_ID algorithm, const char* data, size_t size, std::string& out)
    {
        HCRYPTPROV provider = 0;
        HCRYPTHASH hashHandle = 0;
        if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
            return false;
        bool ok = CryptCreateHash(provider, algorithm, 0, 0, &hashHandle) != FALSE;
        ok = ok && CryptHashData(hashHandle, reinterpret_cast<const BYTE*>(data),
            static_cast<DWORD>(size), 0) != FALSE;
        DWORD hashSize = 0;
        DWORD hashSizeLength = sizeof(hashSize);
        ok = ok && CryptGetHashParam(hashHandle, HP_HASHSIZE,
            reinterpret_cast<BYTE*>(&hashSize), &hashSizeLength, 0) != FALSE;
        std::vector<BYTE> digest(hashSize);
        ok = ok && CryptGetHashParam(hashHandle, HP_HASHVAL, digest.data(), &hashSize, 0) != FALSE;
        if (ok)
        {
            static const char* hex = "0123456789abcdef";
            out.resize(hashSize * 2);
            for (DWORD i = 0; i < hashSize; ++i)
            {
                out[i * 2] = hex[digest[i] >> 4];
                out[i * 2 + 1] = hex[digest[i] & 0x0f];
            }
        }
        if (hashHandle) CryptDestroyHash(hashHandle);
        CryptReleaseContext(provider, 0);
        return ok;
    }

    inline bool aes_ctr_crypt(std::string& data, const std::string& key, const std::string& iv)
    {
        if (key.size() != 32 || iv.size() < 16)
            return false;

        HCRYPTPROV provider = 0;
        HCRYPTKEY cryptoKey = 0;
        if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
            return false;

        struct AesKeyBlob
        {
            BLOBHEADER header;
            DWORD keySize;
            BYTE key[32];
        } blob{};
        blob.header.bType = PLAINTEXTKEYBLOB;
        blob.header.bVersion = CUR_BLOB_VERSION;
        blob.header.aiKeyAlg = CALG_AES_256;
        blob.keySize = 32;
        memcpy(blob.key, key.data(), 32);

        bool ok = CryptImportKey(provider, reinterpret_cast<BYTE*>(&blob), sizeof(blob),
            0, 0, &cryptoKey) != FALSE;
        DWORD mode = CRYPT_MODE_ECB;
        ok = ok && CryptSetKeyParam(cryptoKey, KP_MODE, reinterpret_cast<BYTE*>(&mode), 0);

        std::string counter(iv.data(), 16);
        size_t offset = 0;

        while (ok && offset < data.size())
        {
            std::string keystream = counter;
            DWORD length = 16;
            if (!CryptEncrypt(cryptoKey, 0, FALSE, 0,
                    reinterpret_cast<BYTE*>(&keystream[0]), &length, 16) || length != 16)
            {
                ok = false;
                break;
            }

            for (size_t i = 0; i < 16 && offset + i < data.size(); ++i)
                data[offset + i] = (char)(data[offset + i] ^ keystream[i]);

            offset += 16;

            for (int i = 15; i >= 0; --i)
            {
                if (++reinterpret_cast<unsigned char&>(counter[i]) != 0)
                    break;
            }
        }

        if (cryptoKey) CryptDestroyKey(cryptoKey);
        CryptReleaseContext(provider, 0);
        return ok;
    }

    inline bool aes_cbc_crypt(std::string& data, const std::string& key,
        const std::string& iv, bool encrypting)
    {
        if (key.size() != 32 || iv.size() < 16)
            return false;

        HCRYPTPROV provider = 0;
        HCRYPTKEY cryptoKey = 0;
        if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
            return false;

        struct AesKeyBlob
        {
            BLOBHEADER header;
            DWORD keySize;
            BYTE key[32];
        } blob{};
        blob.header.bType = PLAINTEXTKEYBLOB;
        blob.header.bVersion = CUR_BLOB_VERSION;
        blob.header.aiKeyAlg = CALG_AES_256;
        blob.keySize = 32;
        memcpy(blob.key, key.data(), 32);

        bool ok = CryptImportKey(provider, reinterpret_cast<BYTE*>(&blob), sizeof(blob),
            0, 0, &cryptoKey) != FALSE;
        DWORD mode = CRYPT_MODE_CBC;
        ok = ok && CryptSetKeyParam(cryptoKey, KP_MODE, reinterpret_cast<BYTE*>(&mode), 0);
        ok = ok && CryptSetKeyParam(cryptoKey, KP_IV,
            reinterpret_cast<const BYTE*>(iv.data()), 0);

        if (ok && encrypting)
        {
            DWORD length = static_cast<DWORD>(data.size());
            DWORD capacity = length + 16;
            data.resize(capacity);
            ok = CryptEncrypt(cryptoKey, 0, TRUE, 0,
                reinterpret_cast<BYTE*>(data.data()), &length, capacity) != FALSE;
            if (ok) data.resize(length);
        }
        else if (ok)
        {
            DWORD length = static_cast<DWORD>(data.size());
            ok = CryptDecrypt(cryptoKey, 0, TRUE, 0,
                reinterpret_cast<BYTE*>(data.data()), &length) != FALSE;
            if (ok) data.resize(length);
        }

        if (cryptoKey) CryptDestroyKey(cryptoKey);
        CryptReleaseContext(provider, 0);
        return ok;
    }

    inline std::string base64_encode_bytes(const uint8_t* data, size_t len)
    {
        static const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve(((len + 2) / 3) * 4);

        for (size_t i = 0; i < len; i += 3)
        {
            uint32_t triple = 0;
            int n = 0;

            triple |= uint32_t(data[i]) << 16; n = 1;
            if (i + 1 < len) { triple |= uint32_t(data[i + 1]) << 8; n = 2; }
            if (i + 2 < len) { triple |= uint32_t(data[i + 2]); n = 3; }

            out.push_back(alphabet[(triple >> 18) & 0x3F]);
            out.push_back(alphabet[(triple >> 12) & 0x3F]);
            out.push_back(n >= 2 ? alphabet[(triple >> 6) & 0x3F] : '=');
            out.push_back(n >= 3 ? alphabet[triple & 0x3F] : '=');
        }

        return out;
    }

    inline void lz4_write_len(std::vector<uint8_t>& out, size_t len)
    {
        while (len >= 255)
        {
            out.push_back(255);
            len -= 255;
        }
        out.push_back(uint8_t(len));
    }

    inline std::string lz4_compress_block(const uint8_t* src, size_t srcSize)
    {
        const size_t HASH_SIZE = 1u << 16;
        std::vector<int> hash(HASH_SIZE, -1);

        auto read32 = [&](size_t pos) -> uint32_t
            {
                uint32_t v = 0;
                v |= uint32_t(src[pos + 0]) << 0;
                v |= uint32_t(src[pos + 1]) << 8;
                v |= uint32_t(src[pos + 2]) << 16;
                v |= uint32_t(src[pos + 3]) << 24;
                return v;
            };

        auto hash32 = [&](uint32_t v) -> size_t
            {
                return (v * 2654435761u) >> (32 - 16);
            };

        std::vector<uint8_t> out;
        out.reserve(srcSize + srcSize / 8 + 16);

        size_t anchor = 0;
        size_t i = 0;

        while (i + 4 <= srcSize)
        {
            uint32_t seq = read32(i);
            size_t h = hash32(seq);
            int ref = hash[h];
            hash[h] = int(i);

            bool match = false;
            size_t matchPos = 0;

            if (ref >= 0)
            {
                size_t r = size_t(ref);
                if (i > r && (i - r) <= 0xFFFF)
                {
                    if (r + 4 <= srcSize && read32(r) == seq)
                    {
                        match = true;
                        matchPos = r;
                    }
                }
            }

            if (!match)
            {
                i++;
                continue;
            }

            size_t litLen = i - anchor;
            size_t mLen = 4;
            while (i + mLen < srcSize && matchPos + mLen < srcSize && src[i + mLen] == src[matchPos + mLen])
                mLen++;

            uint8_t token = 0;
            uint8_t litNib = uint8_t((std::min)(litLen, size_t(15)));
            uint8_t matchNib = uint8_t((std::min)(mLen - 4, size_t(15)));
            token = uint8_t((litNib << 4) | matchNib);
            out.push_back(token);

            if (litLen >= 15)
                lz4_write_len(out, litLen - 15);

            out.insert(out.end(), src + anchor, src + i);

            uint16_t offset = uint16_t(i - matchPos);
            out.push_back(uint8_t(offset & 0xFF));
            out.push_back(uint8_t((offset >> 8) & 0xFF));

            if (mLen - 4 >= 15)
                lz4_write_len(out, (mLen - 4) - 15);

            i += mLen;
            anchor = i;

            if (i + 4 <= srcSize)
            {
                size_t end = (std::min)(i, srcSize - 4);
                for (size_t p = i - mLen + 1; p <= end; p++)
                {
                    size_t hh = hash32(read32(p));
                    hash[hh] = int(p);
                }
            }
        }

        if (anchor < srcSize)
        {
            size_t litLen = srcSize - anchor;
            uint8_t token = uint8_t(((std::min)(litLen, size_t(15)) << 4) | 0);
            out.push_back(token);
            if (litLen >= 15)
                lz4_write_len(out, litLen - 15);
            out.insert(out.end(), src + anchor, src + srcSize);
        }

        return std::string(reinterpret_cast<const char*>(out.data()), out.size());
    }

    inline bool lz4_read_len(const uint8_t* in, size_t inSize, size_t& ip, size_t& len)
    {
        size_t s = 0;
        while (true)
        {
            if (ip >= inSize) return false;
            uint8_t v = in[ip++];
            s += v;
            if (v != 255) break;
        }
        len += s;
        return true;
    }

    inline bool lz4_decompress_block(const uint8_t* in, size_t inSize, std::string& out)
    {
        std::vector<uint8_t> dst;
        dst.reserve(inSize * 3);

        size_t ip = 0;
        while (ip < inSize)
        {
            uint8_t token = in[ip++];
            size_t litLen = (token >> 4) & 0xF;
            size_t matchLen = (token & 0xF);

            if (litLen == 15)
            {
                if (!lz4_read_len(in, inSize, ip, litLen))
                    return false;
            }

            if (ip + litLen > inSize)
                return false;

            dst.insert(dst.end(), in + ip, in + ip + litLen);
            ip += litLen;

            if (ip >= inSize)
                break;

            if (ip + 2 > inSize)
                return false;

            uint16_t offset = uint16_t(in[ip]) | (uint16_t(in[ip + 1]) << 8);
            ip += 2;
            if (offset == 0 || offset > dst.size())
                return false;

            matchLen += 4;
            if ((token & 0xF) == 15)
            {
                if (!lz4_read_len(in, inSize, ip, matchLen))
                    return false;
            }

            size_t start = dst.size() - offset;
            for (size_t k = 0; k < matchLen; k++)
                dst.push_back(dst[start + k]);
        }

        out.assign(reinterpret_cast<const char*>(dst.data()), dst.size());
        return true;
    }

    inline int base64encode(lua_State* L)
    {
        size_t len = 0;
        const char* data = luaL_checklstring(L, 1, &len);
        std::string out = base64_encode_bytes(reinterpret_cast<const uint8_t*>(data), len);
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }

    inline int base64decode(lua_State* L)
    {
        size_t len = 0;
        const char* data = luaL_checklstring(L, 1, &len);
        std::string decoded;
        if (!Core::Base64Decode(std::string_view(data, len), decoded))
            luaL_error(L, "invalid base64");
        lua_pushlstring(L, decoded.data(), decoded.size());
        return 1;
    }

    inline int base64_encode(lua_State* L)
    {
        return base64encode(L);
    }

    inline int base64_decode(lua_State* L)
    {
        return base64decode(L);
    }

    inline int generatebytes(lua_State* L)
    {
        const int size = luaL_checkinteger(L, 1);
        if (size < 0 || size > 1024 * 1024)
            luaL_argerror(L, 1, "size must be between 0 and 1048576");
        std::string bytes;
        if (!random_bytes(bytes, static_cast<size_t>(size)))
            luaL_error(L, "failed to generate secure random bytes");
        const std::string encoded = base64_encode_bytes(
            reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
        lua_pushlstring(L, encoded.data(), encoded.size());
        return 1;
    }

    inline int generatekey(lua_State* L)
    {
        lua_pushinteger(L, 32);
        return generatebytes(L);
    }

    enum class CipherMode { CBC, CTR, GCM, ECB };

    static CipherMode cipher_mode(lua_State* L)
    {
        size_t length = 0;
        const char* mode = luaL_optlstring(L, 4, "CBC", &length);
        if (memchr(mode, '\0', length))
            luaL_argerror(L, 4, "invalid AES mode");
        if (length == 7 && _strnicmp(mode, "AES-", 4) == 0)
            mode += 4;
        if (_stricmp(mode, "CBC") == 0) return CipherMode::CBC;
        if (_stricmp(mode, "CTR") == 0) return CipherMode::CTR;
        if (_stricmp(mode, "GCM") == 0) return CipherMode::GCM;
        if (_stricmp(mode, "ECB") == 0) return CipherMode::ECB;
        luaL_argerror(L, 4, "supported AES modes are CBC, CTR, GCM and ECB");
        return CipherMode::CBC;
    }

    static void read_cipher_iv(lua_State* L, CipherMode mode, bool encrypting, std::string& iv)
    {
        const size_t size = mode == CipherMode::ECB ? 0 : mode == CipherMode::GCM ? Core::GcmNonceSize : 16;
        if (lua_isnoneornil(L, 3))
        {
            if (size == 0) return;
            if (!encrypting) luaL_argerror(L, 3, "an IV or GCM nonce is required for decryption");
            if (!random_bytes(iv, size)) luaL_error(L, "failed to generate an IV");
            return;
        }
        size_t length = 0;
        const char* encoded = luaL_checklstring(L, 3, &length);
        const bool legacy = mode == CipherMode::CBC || mode == CipherMode::CTR;
        if (!Core::Base64Decode(std::string_view(encoded, length), iv) || (legacy ? iv.size() < size : iv.size() != size))
            luaL_argerror(L, 3, mode == CipherMode::ECB ? "ECB does not use an IV; pass nil or an empty string" :
                mode == CipherMode::GCM ? "GCM nonce must contain exactly 12 decoded bytes" :
                "IV must contain at least 16 decoded bytes");
        if (legacy)
            iv.resize(size);
    }

    static bool apply_cipher(std::string& data, const std::string& key, const std::string& iv,
        CipherMode mode, bool encrypting, std::string& error)
    {
        if (mode == CipherMode::CTR)
        {
            if (aes_ctr_crypt(data, key, iv)) return true;
            error = "AES-CTR operation failed";
        }
        else if (mode == CipherMode::CBC)
        {
            if (!encrypting && (data.empty() || data.size() % 16))
            {
                error = "invalid AES-CBC ciphertext length";
                return false;
            }
            if (aes_cbc_crypt(data, key, iv, encrypting)) return true;
            error = "AES-CBC operation failed (invalid key, ciphertext or padding)";
        }
        else
        {
            std::string output;
            const bool ok = mode == CipherMode::GCM ?
                Core::AesGcm(data, key, iv, encrypting, output, error) :
                Core::AesEcb(data, key, encrypting, output, error);
            if (ok) data.swap(output);
            return ok;
        }
        return false;
    }

    inline int crypt_encrypt(lua_State* L)
    {
        size_t dataLength = 0, keyLength = 0;
        const char* rawData = luaL_checklstring(L, 1, &dataLength);
        const char* encodedKey = luaL_checklstring(L, 2, &keyLength);
        const CipherMode mode = cipher_mode(L);
        if (dataLength > Core::MaximumDataSize)
            luaL_argerror(L, 1, "data exceeds the 64 MiB limit");

        std::string key;
        if (keyLength != 44 || !Core::Base64Decode(std::string_view(encodedKey, keyLength), key) || key.size() != 32)
            luaL_argerror(L, 2, "key must be a base64 encoded 256-bit key");

        std::string iv;
        read_cipher_iv(L, mode, true, iv);

        std::string encrypted(rawData, dataLength);
        std::string error;
        if (!apply_cipher(encrypted, key, iv, mode, true, error))
            luaL_error(L, "%s", error.c_str());
        const std::string encoded = base64_encode_bytes(
            reinterpret_cast<const uint8_t*>(encrypted.data()), encrypted.size());
        const std::string encodedIv = base64_encode_bytes(
            reinterpret_cast<const uint8_t*>(iv.data()), iv.size());
        lua_pushlstring(L, encoded.data(), encoded.size());
        lua_pushlstring(L, encodedIv.data(), encodedIv.size());
        return 2;
    }

    inline int crypt_decrypt(lua_State* L)
    {
        size_t encryptedLength = 0, keyLength = 0;
        const char* encodedData = luaL_checklstring(L, 1, &encryptedLength);
        const char* encodedKey = luaL_checklstring(L, 2, &keyLength);
        const CipherMode mode = cipher_mode(L);
        if (encryptedLength > ((Core::MaximumDataSize + 18) / 3) * 4)
            luaL_argerror(L, 1, "encrypted data exceeds the 64 MiB limit");

        std::string encrypted, key, iv;
        if (!Core::Base64Decode(std::string_view(encodedData, encryptedLength), encrypted))
            luaL_argerror(L, 1, "encrypted data is not valid base64");
        if (keyLength != 44 || !Core::Base64Decode(std::string_view(encodedKey, keyLength), key) || key.size() != 32)
            luaL_argerror(L, 2, "key must be a base64 encoded 256-bit key");
        read_cipher_iv(L, mode, false, iv);
        std::string error;
        if (!apply_cipher(encrypted, key, iv, mode, false, error))
            luaL_error(L, "%s", error.c_str());
        if (encrypted.size() > Core::MaximumDataSize)
            luaL_argerror(L, 1, "decrypted data exceeds the 64 MiB limit");
        lua_pushlstring(L, encrypted.data(), encrypted.size());
        return 1;
    }

    inline bool software_sha3(const char* variant, const char* data, size_t dataLen, std::string& out)
    {
        if (strcmp(variant, "224") == 0)      out = sha3_impl::sha3(224, data, dataLen);
        else if (strcmp(variant, "256") == 0) out = sha3_impl::sha3(256, data, dataLen);
        else if (strcmp(variant, "384") == 0) out = sha3_impl::sha3(384, data, dataLen);
        else if (strcmp(variant, "512") == 0) out = sha3_impl::sha3(512, data, dataLen);
        else return false;
        return true;
    }

    inline int hash(lua_State* L)
    {
        size_t dataLength = 0;
        const char* data = luaL_checklstring(L, 1, &dataLength);
        const char* algorithm = luaL_optstring(L, 2, "sha384");

        std::string digest;

        if (_stricmp(algorithm, "md5") == 0)
        {
            if (!cryptoapi_hash(CALG_MD5, data, dataLength, digest))
                luaL_error(L, "hash operation failed");
        }
        else if (_stricmp(algorithm, "sha1") == 0)
        {
            if (!cryptoapi_hash(CALG_SHA1, data, dataLength, digest))
                luaL_error(L, "hash operation failed");
        }
        else if (_stricmp(algorithm, "sha224") == 0)
        {
            digest = sha224_impl::sha224(data, dataLength);
        }
        else if (_stricmp(algorithm, "sha256") == 0)
        {
            if (!cryptoapi_hash(CALG_SHA_256, data, dataLength, digest))
                luaL_error(L, "hash operation failed");
        }
        else if (_stricmp(algorithm, "sha384") == 0)
        {
            if (!cryptoapi_hash(CALG_SHA_384, data, dataLength, digest))
                luaL_error(L, "hash operation failed");
        }
        else if (_stricmp(algorithm, "sha512") == 0)
        {
            if (!cryptoapi_hash(CALG_SHA_512, data, dataLength, digest))
                luaL_error(L, "hash operation failed");
        }
        else if (_stricmp(algorithm, "sha3-224") == 0 || _stricmp(algorithm, "sha3_224") == 0)
        {
            digest = sha3_impl::sha3(224, data, dataLength);
        }
        else if (_stricmp(algorithm, "sha3-256") == 0 || _stricmp(algorithm, "sha3_256") == 0)
        {
            digest = sha3_impl::sha3(256, data, dataLength);
        }
        else if (_stricmp(algorithm, "sha3-384") == 0 || _stricmp(algorithm, "sha3_384") == 0)
        {
            digest = sha3_impl::sha3(384, data, dataLength);
        }
        else if (_stricmp(algorithm, "sha3-512") == 0 || _stricmp(algorithm, "sha3_512") == 0)
        {
            digest = sha3_impl::sha3(512, data, dataLength);
        }
        else
        {
            luaL_argerror(L, 2, "unsupported hash algorithm");
        }

        lua_pushlstring(L, digest.data(), digest.size());
        return 1;
    }

    inline int lz4compress(lua_State* L)
    {
        size_t len = 0;
        const char* data = luaL_checklstring(L, 1, &len);
        std::string out = lz4_compress_block(reinterpret_cast<const uint8_t*>(data), len);
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }

    inline int lz4decompress(lua_State* L)
    {
        size_t len = 0;
        const char* data = luaL_checklstring(L, 1, &len);
        std::string out;
        if (!lz4_decompress_block(reinterpret_cast<const uint8_t*>(data), len, out))
            luaL_error(L, "invalid lz4 data");
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }

    int zstdcompress(lua_State* L)
    {
        size_t size = 0;
        const char* data = luaL_checklstring(L, 1, &size);
        const int level = luaL_optinteger(L, 2, 3);
        std::string output, error;
        if (!Core::ZstdCompress(std::string_view(data, size), level, output, error))
            luaL_error(L, "zstdcompress: %s", error.c_str());
        lua_pushlstring(L, output.data(), output.size());
        return 1;
    }

    int zstddecompress(lua_State* L)
    {
        size_t size = 0;
        const char* data = luaL_checklstring(L, 1, &size);
        const int limit = luaL_optinteger(L, 2, static_cast<int>(Core::MaximumDataSize));
        if (limit < 0 || static_cast<size_t>(limit) > Core::MaximumDataSize)
            luaL_argerror(L, 2, "size limit must be between 0 and 67108864");
        std::string output, error;
        if (!Core::ZstdDecompress(std::string_view(data, size), static_cast<size_t>(limit), output, error))
            luaL_error(L, "zstddecompress: %s", error.c_str());
        lua_pushlstring(L, output.data(), output.size());
        return 1;
    }

    std::size_t calculateProtoBytesSize(const Proto* proto) {
        std::size_t size = 2 * sizeof(std::byte);

        for (auto i = 0; i < proto->sizek; i++) {
            switch (const auto currentConstant = &proto->k[i]; currentConstant->tt) {
            case LUA_TNIL:
                size += 1;
                break;
            case LUA_TSTRING: {
                const auto currentConstantString = &currentConstant->value.gc->ts;
                size += currentConstantString->len;
                break;
            }
            case LUA_TNUMBER: {
                size += sizeof(lua_Number);
                break;
            }
            case LUA_TBOOLEAN:
                size += sizeof(int);
                break;
            case LUA_TVECTOR:
                size += sizeof(float) * 3;
                break;
            case LUA_TTABLE: {
                const auto currentConstantTable = &currentConstant->value.gc->h;
                if (currentConstantTable->node != &luaH_dummynode) {
                    for (int nodeI = 0; nodeI < sizenode(currentConstantTable); nodeI++) {
                        const auto currentNode = &currentConstantTable->node[nodeI];
                        if (currentNode->key.tt != LUA_TSTRING)
                            continue;
                        const auto nodeString = &currentNode->key.value.gc->ts;
                        size += nodeString->len;
                    }
                }
                break;
            }
            case LUA_TFUNCTION: {
                const auto constantFunction = &currentConstant->value.gc->cl;
                if (constantFunction->isC) {
                    size += 1;
                    break;
                }
                size += calculateProtoBytesSize(constantFunction->l.p);
                break;
            }
            default:
                break;
            }
        }

        for (auto i = 0; i < proto->sizep; i++)
            size += calculateProtoBytesSize(proto->p[i]);

        size += proto->sizecode * sizeof(Instruction);

        return size;
    }

    std::vector<unsigned char> getProtoBytes(const Proto* proto) {
        std::vector<unsigned char> protoBytes{};
        auto protoBytesSize = calculateProtoBytesSize(proto);
        protoBytes.reserve(protoBytesSize);
        protoBytes.push_back(proto->is_vararg);
        protoBytes.push_back(proto->numparams);

        for (auto i = 0; i < proto->sizek; i++) {
            switch (const auto currentConstant = &proto->k[i]; currentConstant->tt) {
            case LUA_TNIL:
                protoBytes.push_back(0);
                break;
            case LUA_TSTRING: {
                const auto currentConstantString = &currentConstant->value.gc->ts;
                protoBytes.insert(protoBytes.end(),
                    reinterpret_cast<const unsigned char*>(currentConstantString->data),
                    reinterpret_cast<const unsigned char*>(currentConstantString->data) + currentConstantString->len
                );
                break;
            }
            case LUA_TNUMBER: {
                const lua_Number* n = &currentConstant->value.n;
                protoBytes.insert(protoBytes.end(),
                    reinterpret_cast<const unsigned char*>(n),
                    reinterpret_cast<const unsigned char*>(n) + sizeof(lua_Number)
                );
                break;
            }
            case LUA_TBOOLEAN:
                protoBytes.push_back(currentConstant->value.b);
                break;
            case LUA_TVECTOR: {

                const float* v = currentConstant->value.v;
                protoBytes.insert(protoBytes.end(),
                    reinterpret_cast<const unsigned char*>(v),
                    reinterpret_cast<const unsigned char*>(v) + sizeof(float) * 3);
                break;
            }
            case LUA_TTABLE: {
                const auto currentConstantTable = &currentConstant->value.gc->h;
                if (currentConstantTable->node != &luaH_dummynode) {
                    for (int nodeI = 0; nodeI < sizenode(currentConstantTable); nodeI++) {
                        const auto currentNode = &currentConstantTable->node[nodeI];
                        if (currentNode->key.tt != LUA_TSTRING)
                            continue;
                        const auto nodeString = &currentNode->key.value.gc->ts;
                        protoBytes.insert(protoBytes.end(),
                            reinterpret_cast<const unsigned char*>(nodeString->data),
                            reinterpret_cast<const unsigned char*>(nodeString->data) + nodeString->len
                        );
                    }
                }
                break;
            }
            case LUA_TFUNCTION: {
                const auto constantFunction = &currentConstant->value.gc->cl;
                if (constantFunction->isC) {
                    protoBytes.push_back('C');
                    break;
                }

                std::vector<unsigned char> functionBytes = getProtoBytes(constantFunction->l.p);
                protoBytes.insert(protoBytes.end(), functionBytes.data(), functionBytes.data() + functionBytes.size());
                break;
            }
            default:
                break;
            }
        }

        for (auto i = 0; i < proto->sizep; i++) {
            std::vector<unsigned char> currentProtoBytes = getProtoBytes(proto->p[i]);
            protoBytes.insert(protoBytes.end(), currentProtoBytes.data(),
                currentProtoBytes.data() + currentProtoBytes.size()
            );
        }

        protoBytes.insert(protoBytes.end(), reinterpret_cast<const unsigned char*>(proto->code),
            reinterpret_cast<const unsigned char*>(proto->code) + proto->sizecode * sizeof(Instruction)
        );
        return protoBytes;
    }

    inline int random(lua_State* L)
    {
        int n = (int)luaL_checknumber(L, 1);
        if (n < 0)
            luaL_argerror(L, 1, "size must be non-negative");
        if (n == 0) {
            lua_pushlstring(L, "", 0);
            return 1;
        }
        std::vector<BYTE> buf(n);
        if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, buf.data(), (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
            luaL_error(L, "failed to generate random bytes");
        lua_pushlstring(L, reinterpret_cast<const char*>(buf.data()), n);
        return 1;
    }

    inline bool hmac_sha256(const char* key, size_t keyLen,
        const char* data, size_t dataLen,
        std::vector<BYTE>& out)
    {
        BCRYPT_ALG_HANDLE hAlg = nullptr;
        BCRYPT_HASH_HANDLE hHash = nullptr;

        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)))
            return false;

        DWORD hashLen = 0, cbData = 0;
        BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, (PBYTE)&hashLen, sizeof(DWORD), &cbData, 0);

        out.resize(hashLen);
        bool ok = BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, nullptr, 0, (PBYTE)key, (ULONG)keyLen, 0))
            && BCRYPT_SUCCESS(BCryptHashData(hHash, (PBYTE)data, (ULONG)dataLen, 0))
            && BCRYPT_SUCCESS(BCryptFinishHash(hHash, out.data(), hashLen, 0));

        if (hHash) BCryptDestroyHash(hHash);
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return ok;
    }

    inline int hmac(lua_State* L)
    {
        size_t keyLen = 0, dataLen = 0;
        const char* key = luaL_checklstring(L, 1, &keyLen);
        const char* data = luaL_checklstring(L, 2, &dataLen);
        const char* algorithm = luaL_optstring(L, 3, "sha256");

        std::vector<BYTE> digest;

        if (_stricmp(algorithm, "sha256") == 0)
        {
            if (!hmac_sha256(key, keyLen, data, dataLen, digest))
                luaL_error(L, "hmac operation failed");
        }
        else
        {
            luaL_argerror(L, 3, "unsupported hmac algorithm");
        }

        DWORD b64Len = 0;
        CryptBinaryToStringA(digest.data(), (DWORD)digest.size(),
            CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &b64Len);
        std::string b64(b64Len, '\0');
        CryptBinaryToStringA(digest.data(), (DWORD)digest.size(),
            CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, b64.data(), &b64Len);
        while (!b64.empty() && b64.back() == '\0') b64.pop_back();

        lua_pushlstring(L, b64.data(), b64.size());
        return 1;
    }

    int getfunctionhash(lua_State* L) {
        luaL_checktype(L, 1, LUA_TFUNCTION);

        const auto closure = clvalue(L->top - 1);

        if (closure->isC) {
            luaL_argerror(L, 1, "lua function expected, got C closure");
            return 0;
        }

        const Proto* proto = closure->l.p;

        std::vector<unsigned char> protoBytes = getProtoBytes(proto);

        std::string dataToHash(protoBytes.begin(), protoBytes.end());

        std::string hashResult = sha384(dataToHash);

        lua_pushlstring(L, hashResult.c_str(), hashResult.size());
        return 1;
    }

    int getfunctionbytecode(lua_State* L) {
        luaL_checktype(L, 1, LUA_TFUNCTION);

        const auto closure = clvalue(index2addr(L, 1));

        if (!closure || closure->isC) {
            lua_pushnil(L);
            return 1;
        }

        const Proto* proto = closure->l.p;
        if (!proto) {
            lua_pushnil(L);
            return 1;
        }

        std::vector<unsigned char> protoBytes = getProtoBytes(proto);
        lua_pushlstring(L, reinterpret_cast<const char*>(protoBytes.data()), protoBytes.size());
        return 1;
    }

    void ResetLibraryState()
    {

    }

    void register_lib(lua_State* L)
    {
        funcnameinc = 0;

        Runtime->make_global(L, "getfunctionhash", getfunctionhash, funcnameinc++);
        Runtime->make_global(L, "getfunctionbytecode", getfunctionbytecode, funcnameinc++);
        Runtime->make_global(L, "base64encode", base64encode, funcnameinc++);
        Runtime->make_global(L, "base64decode", base64decode, funcnameinc++);
        Runtime->make_global(L, "base64_encode", base64_encode, funcnameinc++);
        Runtime->make_global(L, "base64_decode", base64_decode, funcnameinc++);
        Runtime->make_global(L, "lz4compress", lz4compress, funcnameinc++);
        Runtime->make_global(L, "lz4decompress", lz4decompress, funcnameinc++);
        Runtime->make_global(L, "zstdcompress", zstdcompress, funcnameinc++);
        Runtime->make_global(L, "zstddecompress", zstddecompress, funcnameinc++);

        lua_newtable(L);
        lua_setreadonly(L, -1, false);
        Runtime->make_table_function(L, "encode", base64encode, funcnameinc++);
        Runtime->make_table_function(L, "decode", base64decode, funcnameinc++);
        lua_setreadonly(L, -1, true);
        lua_setglobal(L, "base64");

        lua_newtable(L);
        lua_setreadonly(L, -1, false);
        Runtime->make_table_function(L, "base64encode", base64encode, funcnameinc++);
        Runtime->make_table_function(L, "base64decode", base64decode, funcnameinc++);
        Runtime->make_table_function(L, "base64_encode", base64_encode, funcnameinc++);
        Runtime->make_table_function(L, "base64_decode", base64_decode, funcnameinc++);
        Runtime->make_table_function(L, "encrypt", crypt_encrypt, funcnameinc++);
        Runtime->make_table_function(L, "decrypt", crypt_decrypt, funcnameinc++);
        Runtime->make_table_function(L, "generatebytes", generatebytes, funcnameinc++);
        Runtime->make_table_function(L, "generatekey", generatekey, funcnameinc++);
        Runtime->make_table_function(L, "hash", hash, funcnameinc++);
        Runtime->make_table_function(L, "hmac", hmac, funcnameinc++);
        Runtime->make_table_function(L, "random", random, funcnameinc++);
        Runtime->make_table_function(L, "lz4compress", lz4compress, funcnameinc++);
        Runtime->make_table_function(L, "lz4decompress", lz4decompress, funcnameinc++);
        Runtime->make_table_function(L, "zstdcompress", zstdcompress, funcnameinc++);
        Runtime->make_table_function(L, "zstddecompress", zstddecompress, funcnameinc++);
        lua_getfield(L, -1, "zstdcompress");
        lua_setfield(L, -2, "zstd_compress");
        lua_getfield(L, -1, "zstddecompress");
        lua_setfield(L, -2, "zstd_decompress");

        lua_newtable(L);
        lua_setreadonly(L, -1, false);
        Runtime->make_table_function(L, "encode", base64encode, funcnameinc++);
        Runtime->make_table_function(L, "decode", base64decode, funcnameinc++);
        Runtime->make_table_function(L, "lz4compress", lz4compress, funcnameinc++);
        Runtime->make_table_function(L, "lz4decompress", lz4decompress, funcnameinc++);
        lua_setreadonly(L, -1, true);
        lua_setfield(L, -2, "base64");

        lua_setreadonly(L, -1, true);
        lua_setglobal(L, "crypt");
    }
}
