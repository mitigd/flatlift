#include "win32/win32.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t call(Ctx *c, const char *name, unsigned count, ...) {
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        st(c, c->r[ESP] + 4 + i * 4, va_arg(args, unsigned), 4);
    va_end(args);
    for (size_t i = 0; i < advapi32_crypt_api_count; ++i) {
        const ApiDef *api = &advapi32_crypt_apis[i];
        if (!strcmp(name, api->name)) {
            assert((unsigned)api->nargs == count);
            return api->fn(c);
        }
    }
    assert(!"missing API");
    return 0;
}

int main(void) {
    Ctx c = {0};
    c.memsz = 0x100000;
    c.mem = calloc(1, c.memsz);
    c.fs = LOW;
    c.r[ESP] = 0x18000;
    assert(c.mem);
    const uint32_t out = 0x20000, data = 0x20100, len = 0x20200;
    assert(!call(&c, "CryptAcquireContextA", 5, out, 0u, 0u, 1u, 0u));
    assert(ld(&c, c.fs + 0x34, 4) == 0x80090009);
    assert(call(&c, "CryptAcquireContextA", 5, out, 0u, 0u, 1u, 0xf0000000u));
    uint32_t provider = ld(&c, out, 4);
    assert(!call(&c, "CryptCreateHash", 5, provider, 0xffffffffu, 0u, 0u, out));
    assert(ld(&c, c.fs + 0x34, 4) == 0x80090008);
    assert(call(&c, "CryptCreateHash", 5, provider, 0x8004u, 0u, 0u, out));
    uint32_t hash = ld(&c, out, 4);
    memcpy(c.mem + data, "abc", 3);
    assert(!call(&c, "CryptHashData", 4, hash, c.memsz - 1, 3u, 0u));
    assert(call(&c, "CryptHashData", 4, hash, data, 1u, 0u));
    assert(call(&c, "CryptGetHashParam", 5, hash, 2u, 0u, len, 0u));
    assert(ld(&c, len, 4) == 20); /* a size query must not finalize the hash */
    assert(call(&c, "CryptHashData", 4, hash, data + 1, 2u, 0u));
    st(&c, len, 19, 4);
    st(&c, out, 0xdeadbeefu, 4);
    assert(!call(&c, "CryptGetHashParam", 5, hash, 2u, out, len, 0u));
    assert(ld(&c, len, 4) == 20 && ld(&c, out, 4) == 0xdeadbeefu);
    assert(ld(&c, c.fs + 0x34, 4) == 234);
    assert(!call(&c, "CryptGetHashParam", 5, hash, 2u, c.memsz - 19, len, 0u));
    st(&c, out + 20, 0xdeadbeefu, 4);
    assert(call(&c, "CryptGetHashParam", 5, hash, 2u, out, len, 0u));
    const unsigned char abc_sha1[20] = {
        0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e,
        0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d
    };
    assert(!memcmp(c.mem + out, abc_sha1, 20));
    assert(ld(&c, out + 20, 4) == 0xdeadbeefu);
    assert(call(&c, "CryptGetHashParam", 5, hash, 2u, out, len, 0u));
    assert(!memcmp(c.mem + out, abc_sha1, 20));
    assert(!call(&c, "CryptHashData", 4, hash, data, 1u, 0u));
    assert(ld(&c, c.fs + 0x34, 4) == 0x8009000c);
    st(&c, len, 4, 4);
    assert(call(&c, "CryptGetHashParam", 5, hash, 1u, out, len, 0u));
    assert(ld(&c, out, 4) == 0x8004);
    assert(call(&c, "CryptGetHashParam", 5, hash, 4u, out, len, 0u));
    assert(ld(&c, out, 4) == 20);
    assert(call(&c, "CryptDestroyHash", 1, hash));
    assert(!call(&c, "CryptDestroyHash", 1, hash));
    assert(call(&c, "CryptCreateHash", 5, provider, 0x8004u, 0u, 0u, out));
    hash = ld(&c, out, 4);
    assert(call(&c, "CryptHashData", 4, hash, 0u, 0u, 0u));
    st(&c, len, 20, 4);
    assert(call(&c, "CryptGetHashParam", 5, hash, 2u, out, len, 0u));
    const unsigned char empty_sha1[20] = {
        0xda,0x39,0xa3,0xee,0x5e,0x6b,0x4b,0x0d,0x32,0x55,
        0xbf,0xef,0x95,0x60,0x18,0x90,0xaf,0xd8,0x07,0x09
    };
    assert(!memcmp(c.mem + out, empty_sha1, 20));
    assert(call(&c, "CryptReleaseContext", 2, provider, 0u));
    assert(!call(&c, "CryptDestroyHash", 1, hash));
    assert(!call(&c, "CryptReleaseContext", 2, provider, 0u));
    assert(!call(&c, "CryptCreateHash", 5, provider, 0x8004u, 0u, 0u, out));
    free(c.mem);
    puts("CryptoAPI: SHA-1 vectors, incremental hashing, guest buffers and handle cleanup passed");
}
