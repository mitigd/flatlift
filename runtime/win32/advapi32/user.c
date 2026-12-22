/* advapi32/user.c: GetUserNameW from the host login. */
#include "../win32.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <pwd.h>
#include <unistd.h>
#endif

static void set_last_error(Ctx *c, uint32_t e) { st(c, c->fs + 0x34u, e, 4); } /* TEB.LastErrorValue */

static const char *host_user_name(void) {
#ifdef _WIN32
    return fl_host_user_name();
#else
    const char *name = getenv("USER");
    if (name && *name) return name;
    struct passwd *pw = getpwuid(getuid());
    return pw && pw->pw_name && *pw->pw_name ? pw->pw_name : NULL;
#endif
}

/* BOOL GetUserNameW(LPWSTR buffer, LPDWORD size): size counts WCHARs including the NUL. */
static uint32_t api_GetUserNameW(Ctx *c) {
    uint32_t buf = ARG(0), psize = ARG(1);
    const char *name = host_user_name();
    if (!name) { set_last_error(c, 1317u); return 0; } /* ERROR_NONE_MAPPED */
    uint32_t need = (uint32_t)strlen(name) + 1u;
    if (!psize) { set_last_error(c, 998u); return 0; } /* ERROR_NOACCESS */
    uint32_t cap = ld(c, psize, 4);
    st(c, psize, need, 4);
    if (!buf || cap < need) { set_last_error(c, 122u); return 0; } /* ERROR_INSUFFICIENT_BUFFER */
    for (uint32_t i = 0; i < need; ++i) st(c, buf + 2u * i, (uint8_t)name[i], 2);
    return 1;
}

const ApiDef advapi32_user_apis[] = {
    {"advapi32.dll", "GetUserNameW", 2, api_GetUserNameW},
};
const size_t advapi32_user_api_count = sizeof(advapi32_user_apis) / sizeof(advapi32_user_apis[0]);
