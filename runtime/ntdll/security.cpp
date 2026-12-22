/* PE32 tokens and the SID/ACL operations used by Wine's access checks.
 * Guest membership is limited to Everyone, Users and Authenticated Users. */
extern "C" {
#include "ntdll.h"
}
#include <map>
#include <mutex>

namespace {
constexpr uint32_t invalid_handle = 0xc0000008u, denied = 0xc0000022u;
constexpr uint32_t invalid_sid = 0xc0000078u, invalid_acl = 0xc0000077u, invalid_sd = 0xc0000079u;
std::mutex mutex;
struct Token { uint32_t access, type, level = 2; };
std::map<uint32_t, Token> tokens;
uint32_t next_token = 0x53000000;
bool valid(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}
uint32_t sid_size(Ctx *c, uint32_t p) {
    if (!valid(c, p, 8) || ld(c, p, 1) != 1 || ld(c, p + 1, 1) > 15) return 0;
    uint32_t size = 8 + 4 * ld(c, p + 1, 1);
    return valid(c, p, size) ? size : 0;
}
bool acl_valid(Ctx *c, uint32_t p) {
    if (!valid(c, p, 8) || (ld(c, p, 1) != 2 && ld(c, p, 1) != 4)) return false;
    uint32_t size = ld(c, p + 2, 2), offset = 8;
    if (size < 8 || !valid(c, p, size)) return false;
    for (uint32_t i = 0; i < ld(c, p + 4, 2); ++i) {
        if (size - offset < 4) return false;
        uint32_t bytes = ld(c, p + offset + 2, 2);
        if (bytes < 4 || bytes % 4 || bytes > size - offset) return false;
        offset += bytes;
    }
    return true;
}
uint32_t sd_pointer(Ctx *c, uint32_t sd, unsigned field) {
    uint32_t p = ld(c, sd + field, 4);
    if (p && (ld(c, sd + 2, 2) & 0x8000)) {
        if (p > c->memsz - sd) return 0xffffffffu;
        p += sd;
    }
    return p;
}
bool sd_valid(Ctx *c, uint32_t p) {
    if (!valid(c, p, 20) || ld(c, p, 1) != 1) return false;
    for (unsigned field : {4u, 8u}) {
        uint32_t sid = sd_pointer(c, p, field);
        if (sid && !sid_size(c, sid)) return false;
    }
    for (unsigned field : {12u, 16u}) {
        uint32_t bit = field == 12 ? 0x10 : 4;
        if (!(ld(c, p + 2, 2) & bit)) continue;
        uint32_t acl = sd_pointer(c, p, field);
        if (acl && !acl_valid(c, acl)) return false;
    }
    return true;
}
bool member(Ctx *c, uint32_t sid) {
    uint32_t size = sid_size(c, sid);
    if (!size) return false;
    const uint8_t world[12] = {1,1,0,0,0,0,0,1,0,0,0,0};
    const uint8_t users[16] = {1,2,0,0,0,0,0,5,32,0,0,0,33,2,0,0};
    const uint8_t authenticated[12] = {1,1,0,0,0,0,0,5,11,0,0,0};
    return (size == 12 && (!memcmp(c->mem + sid, world, 12) || !memcmp(c->mem + sid, authenticated, 12))) ||
           (size == 16 && !memcmp(c->mem + sid, users, 16));
}
uint32_t open_thread(Ctx *c) {
    if (!valid(c, ARG(3), 4)) return STATUS_INVALID_PARAMETER;
    if (ARG(0) != 0xfffffffeu && nt_object_kind(ARG(0)) != NT_OBJECT_THREAD) return invalid_handle;
    return 0xc000007cu; /* STATUS_NO_TOKEN: no thread impersonation is installed */
}
uint32_t open_process(Ctx *c) {
    if (!valid(c, ARG(2), 4)) return STATUS_INVALID_PARAMETER;
    if (ARG(0) != 0xffffffffu) return invalid_handle;
    /* Query, duplication and impersonation only; no privilege adjustment. */
    if (ARG(1) & ~0xeu) return denied;
    std::lock_guard lock(mutex);
    uint32_t handle = next_token++;
    tokens.emplace(handle, Token{ARG(1), 1});
    st(c, ARG(2), handle, 4);
    return 0;
}
uint32_t duplicate(Ctx *c) {
    std::lock_guard lock(mutex);
    auto it = tokens.find(ARG(0));
    if (it == tokens.end()) return invalid_handle;
    if (!(it->second.access & 2)) return denied;
    if (!valid(c, ARG(5), 4) || (ARG(4) != 1 && ARG(4) != 2)) return STATUS_INVALID_PARAMETER;
    if (ARG(1) & ~0xeu) return denied;
    uint32_t level = 2;
    if (ARG(2)) {
        if (!valid(c, ARG(2), 24)) return STATUS_INVALID_PARAMETER;
        uint32_t qos = ld(c, ARG(2) + 20, 4);
        if (qos) {
            if (!valid(c, qos, 12) || ld(c, qos, 4) < 12) return STATUS_INVALID_PARAMETER;
            level = ld(c, qos + 4, 4);
        }
    }
    if (level > 3) return STATUS_INVALID_PARAMETER;
    if (it->second.type == 2 && level > it->second.level) return 0xc00000a5u;
    uint32_t handle = next_token++;
    tokens.emplace(handle, Token{ARG(1) ? ARG(1) : it->second.access, ARG(4), level});
    st(c, ARG(5), handle, 4);
    return 0;
}
uint32_t allocate_sid(Ctx *c) {
    uint32_t count = ARG(1);
    if (count > 8 || !valid(c, ARG(0), 6) || !valid(c, ARG(10), 4)) return STATUS_INVALID_PARAMETER;
    uint32_t p = win32_guest_alloc(c, 8 + count * 4);
    if (!p) return STATUS_NO_MEMORY;
    st(c, p, 1, 1); st(c, p + 1, count, 1);
    memcpy(c->mem + p + 2, c->mem + ARG(0), 6);
    for (uint32_t i = 0; i < count; ++i) st(c, p + 8 + i * 4, ARG(i + 2), 4);
    st(c, ARG(10), p, 4);
    return 0;
}
uint32_t free_sid(Ctx *) { return 0; } /* guest allocator is monotonic */
uint32_t length_sid(Ctx *c) { return sid_size(c, ARG(0)); }
uint32_t create_sd(Ctx *c) {
    if (!valid(c, ARG(0), 20)) return STATUS_INVALID_PARAMETER;
    if (ARG(1) != 1) return 0xc0000058u; /* STATUS_UNKNOWN_REVISION */
    memset(c->mem + ARG(0), 0, 20); st(c, ARG(0), 1, 1);
    return 0;
}
uint32_t valid_sd(Ctx *c) { return sd_valid(c, ARG(0)); }
uint32_t set_sid(Ctx *c, unsigned field, uint32_t defaulted) {
    uint32_t sd = ARG(0), sid = ARG(1);
    if (!sd_valid(c, sd) || (ld(c, sd + 2, 2) & 0x8000)) return invalid_sd;
    if (sid && !sid_size(c, sid)) return invalid_sid;
    uint32_t control = ld(c, sd + 2, 2) & ~defaulted;
    if (ARG(2)) control |= defaulted;
    st(c, sd + field, sid, 4); st(c, sd + 2, control, 2);
    return 0;
}
uint32_t set_owner(Ctx *c) { return set_sid(c, 4, 1); }
uint32_t set_group(Ctx *c) { return set_sid(c, 8, 2); }
uint32_t set_dacl(Ctx *c) {
    uint32_t sd = ARG(0), acl = ARG(2);
    if (!sd_valid(c, sd) || (ld(c, sd + 2, 2) & 0x8000)) return invalid_sd;
    if (ARG(1) && acl && !acl_valid(c, acl)) return invalid_acl;
    uint32_t control = ld(c, sd + 2, 2) & ~0xcu;
    if (ARG(1)) control |= 4 | (ARG(3) ? 8 : 0);
    st(c, sd + 16, ARG(1) ? acl : 0, 4); st(c, sd + 2, control, 2);
    return 0;
}
uint32_t create_acl(Ctx *c) {
    if (ARG(1) < 8 || ARG(1) > 0xffff || !valid(c, ARG(0), ARG(1))) return STATUS_INVALID_PARAMETER;
    if (ARG(2) != 2 && ARG(2) != 4) return 0xc0000058u;
    memset(c->mem + ARG(0), 0, 8);
    st(c, ARG(0), ARG(2), 1); st(c, ARG(0) + 2, ARG(1), 2);
    return 0;
}
uint32_t add_ace(Ctx *c) {
    uint32_t acl = ARG(0), sid = ARG(3), size = sid_size(c, sid);
    if (!acl_valid(c, acl)) return invalid_acl;
    if (!size) return invalid_sid;
    if (ARG(1) != 2 && ARG(1) != 4) return 0xc0000058u;
    uint32_t count = ld(c, acl + 4, 2), offset = 8;
    for (uint32_t i = 0; i < count; ++i) offset += ld(c, acl + offset + 2, 2);
    if (size + 8 > ld(c, acl + 2, 2) - offset) return 0xc0000099u; /* STATUS_ALLOTTED_SPACE_EXCEEDED */
    st(c, acl + offset, 0, 2); /* ACCESS_ALLOWED_ACE_TYPE, no inheritance flags */
    st(c, acl + offset + 2, size + 8, 2); st(c, acl + offset + 4, ARG(2), 4);
    memcpy(c->mem + acl + offset + 8, c->mem + sid, size);
    st(c, acl + 4, count + 1, 2);
    return 0;
}
uint32_t map_generic(Ctx *c, uint32_t mask, uint32_t mapping) {
    uint32_t result = mask & 0x0fffffffu;
    for (unsigned i = 0; i < 4; ++i) if (mask & (0x80000000u >> i)) result |= ld(c, mapping + 4 * i, 4);
    return result;
}
uint32_t access_check(Ctx *c) {
    std::lock_guard lock(mutex);
    auto it = tokens.find(ARG(1));
    if (it == tokens.end()) return invalid_handle;
    if (!(it->second.access & 8)) return denied;
    if (it->second.type != 2) return 0xc000005cu; /* STATUS_NO_IMPERSONATION_TOKEN */
    if (it->second.level < 1) return 0xc00000a5u; /* STATUS_BAD_IMPERSONATION_LEVEL */
    if (!sd_valid(c, ARG(0))) return invalid_sd;
    if (!valid(c, ARG(3), 16) || !valid(c, ARG(5), 4) || !valid(c, ARG(6), 4) || !valid(c, ARG(7), 4))
        return STATUS_INVALID_PARAMETER;
    uint32_t cap = ld(c, ARG(5), 4);
    st(c, ARG(5), 8, 4);
    if (cap < 8) return 0xc0000023u; /* STATUS_BUFFER_TOO_SMALL */
    if (!valid(c, ARG(4), 8)) return STATUS_INVALID_PARAMETER;
    st(c, ARG(4), 0, 4); st(c, ARG(4) + 4, 0, 4); /* no privileges used */
    uint32_t desired = map_generic(c, ARG(2), ARG(3));
    if (desired & 0x02000000u) return STATUS_NOT_IMPLEMENTED; /* MAXIMUM_ALLOWED */
    uint32_t remaining = desired, sd = ARG(0), acl = sd_pointer(c, sd, 16);
    if (!(ld(c, sd + 2, 2) & 4) || !acl) remaining = 0; /* absent/null DACL */
    else {
        uint32_t offset = 8;
        for (uint32_t i = 0; i < ld(c, acl + 4, 2) && remaining; ++i) {
            uint32_t ace = acl + offset, bytes = ld(c, ace + 2, 2);
            offset += bytes;
            if (ld(c, ace + 1, 1) & 8) continue; /* INHERIT_ONLY_ACE */
            uint32_t type = ld(c, ace, 1);
            if (type > 1) return STATUS_NOT_IMPLEMENTED;
            if (bytes < 16 || !sid_size(c, ace + 8) || sid_size(c, ace + 8) > bytes - 8) return invalid_acl;
            if (!member(c, ace + 8)) continue;
            uint32_t mask = map_generic(c, ld(c, ace + 4, 4), ARG(3));
            if (type == 1 && (remaining & mask)) break;
            if (type == 0) remaining &= ~mask;
        }
    }
    if (desired & 0x01000000u) remaining |= 0x01000000u; /* no SeSecurityPrivilege */
    st(c, ARG(6), remaining ? 0 : desired, 4);
    st(c, ARG(7), remaining ? denied : 0, 4);
    return 0;
}
} // namespace

extern "C" int nt_security_close(uint32_t handle) {
    std::lock_guard lock(mutex);
    return tokens.erase(handle) != 0;
}
extern "C" const ApiDef ntdll_security_apis[] = {
    {"ntdll.dll", "NtOpenThreadToken", 4, open_thread},
    {"ntdll.dll", "NtOpenProcessToken", 3, open_process},
    {"ntdll.dll", "NtDuplicateToken", 6, duplicate},
    {"ntdll.dll", "NtAccessCheck", 8, access_check},
    {"ntdll.dll", "RtlAllocateAndInitializeSid", 11, allocate_sid},
    {"ntdll.dll", "RtlFreeSid", 1, free_sid},
    {"ntdll.dll", "RtlLengthSid", 1, length_sid},
    {"ntdll.dll", "RtlCreateSecurityDescriptor", 2, create_sd},
    {"ntdll.dll", "RtlValidSecurityDescriptor", 1, valid_sd},
    {"ntdll.dll", "RtlSetOwnerSecurityDescriptor", 3, set_owner},
    {"ntdll.dll", "RtlSetGroupSecurityDescriptor", 3, set_group},
    {"ntdll.dll", "RtlSetDaclSecurityDescriptor", 4, set_dacl},
    {"ntdll.dll", "RtlCreateAcl", 3, create_acl},
    {"ntdll.dll", "RtlAddAccessAllowedAce", 4, add_ace},
};
extern "C" const size_t ntdll_security_api_count = sizeof ntdll_security_apis / sizeof ntdll_security_apis[0];
