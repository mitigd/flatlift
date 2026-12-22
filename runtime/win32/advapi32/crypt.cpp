/* CryptoAPI verification contexts and SHA-1 hashing (BCrypt on Windows, built in elsewhere). */
extern "C" {
#include "../win32.h"
}
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <sys/random.h>
#include <cstring>
#endif
#include <map>
#include <memory>
#include <mutex>
#include <set>

#ifdef _WIN32
/* BCrypt behind the EVP calls this file makes; SHA-1 only. */
struct EVP_MD_CTX;
struct EVP_MD;
struct ENGINE;
namespace {
EVP_MD_CTX *sha1_new() { return static_cast<EVP_MD_CTX *>(fl_host_sha1_new()); }
void sha1_free(EVP_MD_CTX *ctx) { fl_host_sha1_free(ctx); }
const EVP_MD *sha1_md() { return nullptr; }
int sha1_init(EVP_MD_CTX *, const EVP_MD *, ENGINE *) { return 1; }
int sha1_update(EVP_MD_CTX *ctx, const void *data, size_t n) { return fl_host_sha1_update(ctx, data, n); }
int sha1_final(EVP_MD_CTX *ctx, unsigned char *md, unsigned int *len) {
    *len = 20;
    return fl_host_sha1_final(ctx, md);
}
struct Crypto {
    decltype(&sha1_new) create = sha1_new;
    decltype(&sha1_free) destroy = sha1_free;
    decltype(&sha1_md) sha1 = sha1_md;
    decltype(&sha1_init) init = sha1_init;
    decltype(&sha1_update) update = sha1_update;
    decltype(&sha1_final) finish = sha1_final;
    bool ready() const { return true; }
};
#else
/* SHA-1 (FIPS 180-4) behind the same calls; no host crypto library needed. */
struct EVP_MD_CTX {
    uint32_t h[5];
    uint64_t length = 0;
    unsigned char block[64];
    size_t used = 0;
};
struct EVP_MD;
struct ENGINE;
namespace {
uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
void sha1_block(EVP_MD_CTX *c, const unsigned char *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i)
        w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = c->h[0], b = c->h[1], d = c->h[3], e = c->h[4], cc = c->h[2];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) { f = (b & cc) | (~b & d); k = 0x5a827999; }
        else if (i < 40) { f = b ^ cc ^ d; k = 0x6ed9eba1; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8f1bbcdc; }
        else { f = b ^ cc ^ d; k = 0xca62c1d6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}
EVP_MD_CTX *sha1_new() { return new EVP_MD_CTX; }
void sha1_free(EVP_MD_CTX *ctx) { delete ctx; }
const EVP_MD *sha1_md() { return nullptr; }
int sha1_init(EVP_MD_CTX *c, const EVP_MD *, ENGINE *) {
    const uint32_t init[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    std::memcpy(c->h, init, sizeof init);
    c->length = 0; c->used = 0;
    return 1;
}
int sha1_update(EVP_MD_CTX *c, const void *data, size_t n) {
    auto *p = static_cast<const unsigned char *>(data);
    c->length += n;
    while (n) {
        size_t take = 64 - c->used < n ? 64 - c->used : n;
        std::memcpy(c->block + c->used, p, take);
        c->used += take; p += take; n -= take;
        if (c->used == 64) { sha1_block(c, c->block); c->used = 0; }
    }
    return 1;
}
int sha1_final(EVP_MD_CTX *c, unsigned char *md, unsigned int *len) {
    uint64_t bits = c->length * 8;
    unsigned char pad = 0x80, zero = 0;
    sha1_update(c, &pad, 1);
    while (c->used != 56) sha1_update(c, &zero, 1);
    unsigned char tail[8];
    for (int i = 0; i < 8; ++i) tail[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
    sha1_update(c, tail, 8);
    for (int i = 0; i < 20; ++i) md[i] = static_cast<unsigned char>(c->h[i / 4] >> (24 - 8 * (i % 4)));
    *len = 20;
    return 1;
}
struct Crypto {
    decltype(&sha1_new) create = sha1_new;
    decltype(&sha1_free) destroy = sha1_free;
    decltype(&sha1_md) sha1 = sha1_md;
    decltype(&sha1_init) init = sha1_init;
    decltype(&sha1_update) update = sha1_update;
    decltype(&sha1_final) finish = sha1_final;
    bool ready() const { return true; }
};
#endif
Crypto& crypto() { static Crypto api; return api; }
struct Hash {
    uint32_t provider;
    EVP_MD_CTX *context;
    bool finished = false;
    unsigned char digest[20] = {};
    Hash(uint32_t p, EVP_MD_CTX *ctx) : provider(p), context(ctx) {}
    ~Hash() { crypto().destroy(context); }
};
std::mutex mutex;
std::set<uint32_t> providers;
std::map<uint32_t, std::unique_ptr<Hash>> hashes;
uint32_t next_handle = 0x60000000;

bool valid(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}
uint32_t error(Ctx *c, uint32_t value) {
    if (valid(c, c->fs, 0x38)) st(c, c->fs + 0x34, value, 4);
    return 0;
}

uint32_t acquire(Ctx *c) {
    std::lock_guard lock(mutex);
    if (!valid(c, ARG(0), 4)) return error(c, 87);
    if (ARG(3) != 1) return error(c, 0x80090014); /* NTE_BAD_PROV_TYPE */
    if (ARG(2)) return error(c, 0x80090013); /* NTE_BAD_PROVIDER: default provider only */
    if (ARG(4) != 0xf0000000u) return error(c, 0x80090009); /* CRYPT_VERIFYCONTEXT only */
    if (ARG(1)) return error(c, 0x80090016); /* NTE_BAD_KEYSET: no persisted containers */
    if (!crypto().ready()) return error(c, 0x8009001d); /* NTE_PROVIDER_DLL_FAIL */
    uint32_t handle = next_handle++;
    providers.insert(handle);
    st(c, ARG(0), handle, 4);
    return 1;
}
uint32_t release(Ctx *c) {
    std::lock_guard lock(mutex);
    if (ARG(1)) return error(c, 0x80090009);
    if (!providers.erase(ARG(0))) return error(c, 0x80090001); /* NTE_BAD_UID */
    for (auto it = hashes.begin(); it != hashes.end();) {
        if (it->second->provider == ARG(0)) it = hashes.erase(it);
        else ++it;
    }
    return 1;
}
uint32_t create_hash(Ctx *c) {
    std::lock_guard lock(mutex);
    if (!providers.count(ARG(0))) return error(c, 0x80090001);
    if (ARG(1) != 0x8004) return error(c, 0x80090008); /* CALG_SHA1 / NTE_BAD_ALGID */
    if (ARG(2)) return error(c, 0x80090003); /* NTE_BAD_KEY */
    if (ARG(3)) return error(c, 0x80090009);
    if (!valid(c, ARG(4), 4)) return error(c, 87);
    auto& api = crypto();
    EVP_MD_CTX *context = api.create();
    if (!context) return error(c, 8);
    if (api.init(context, api.sha1(), nullptr) != 1) {
        api.destroy(context);
        return error(c, 0x80090020); /* NTE_FAIL */
    }
    uint32_t handle = next_handle++;
    hashes.emplace(handle, std::make_unique<Hash>(ARG(0), context));
    st(c, ARG(4), handle, 4);
    return 1;
}
uint32_t hash_data(Ctx *c) {
    std::lock_guard lock(mutex);
    auto it = hashes.find(ARG(0));
    if (it == hashes.end()) return error(c, 0x80090002); /* NTE_BAD_HASH */
    if (ARG(3)) return error(c, 0x80090009);
    if (it->second->finished) return error(c, 0x8009000c); /* NTE_BAD_HASH_STATE */
    if (ARG(2) && !valid(c, ARG(1), ARG(2))) return error(c, 87);
    if (ARG(2) && crypto().update(it->second->context, c->mem + ARG(1), ARG(2)) != 1)
        return error(c, 0x80090020);
    return 1;
}
uint32_t hash_param(Ctx *c) {
    std::lock_guard lock(mutex);
    auto it = hashes.find(ARG(0));
    if (it == hashes.end()) return error(c, 0x80090002);
    if (ARG(4)) return error(c, 0x80090009);
    if (!valid(c, ARG(3), 4)) return error(c, 87);
    uint32_t param = ARG(1), out = ARG(2);
    if (param != 1 && param != 2 && param != 4) return error(c, 0x8009000a); /* NTE_BAD_TYPE */
    uint32_t needed = param == 2 ? 20 : 4, size = ld(c, ARG(3), 4);
    st(c, ARG(3), needed, 4);
    if (!out) return 1;
    if (size < needed) return error(c, 234); /* ERROR_MORE_DATA */
    if (!valid(c, out, needed)) return error(c, 87);
    Hash& hash = *it->second;
    if (param == 2) { /* HP_HASHVAL finalizes the hash */
        if (!hash.finished) {
            unsigned int length = 0;
            if (crypto().finish(hash.context, hash.digest, &length) != 1 || length != 20)
                return error(c, 0x80090020);
            hash.finished = true;
        }
        memcpy(c->mem + out, hash.digest, needed);
    } else st(c, out, param == 1 ? 0x8004 : 20, 4); /* HP_ALGID / HP_HASHSIZE */
    return 1;
}
uint32_t destroy_hash(Ctx *c) {
    std::lock_guard lock(mutex);
    if (!hashes.erase(ARG(0))) return error(c, 0x80090002);
    return 1;
}
/* BOOLEAN SystemFunction036(PVOID buffer, ULONG length): RtlGenRandom. */
uint32_t gen_random(Ctx *c) {
    uint32_t buf = ARG(0), len = ARG(1);
    if (!len) return 1;
    if (buf < LOW || buf > c->memsz || len > c->memsz - buf) return 0;
#ifdef _WIN32
    return fl_host_random(c->mem + buf, len) ? 1 : 0;
#else
    for (uint32_t done = 0; done < len;) {
        ssize_t n = getrandom(c->mem + buf + done, len - done, 0);
        if (n <= 0) return 0;
        done += (uint32_t)n;
    }
    return 1;
#endif
}
} // namespace

extern "C" const ApiDef advapi32_crypt_apis[] = {
    {"advapi32.dll", "SystemFunction036", 2, gen_random},
    {"advapi32.dll", "CryptAcquireContextA", 5, acquire},
    {"advapi32.dll", "CryptReleaseContext", 2, release},
    {"advapi32.dll", "CryptCreateHash", 5, create_hash},
    {"advapi32.dll", "CryptHashData", 4, hash_data},
    {"advapi32.dll", "CryptGetHashParam", 5, hash_param},
    {"advapi32.dll", "CryptDestroyHash", 1, destroy_hash},
};
extern "C" const size_t advapi32_crypt_api_count = sizeof advapi32_crypt_apis / sizeof advapi32_crypt_apis[0];
