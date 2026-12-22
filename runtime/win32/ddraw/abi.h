/* Interface declarations use __stdcall for the PE32 guest ABI.
 * Native calls use the host ABI; the flatlift dispatcher pops guest arguments. */
#pragma once
#ifndef _WIN32
#ifndef __stdcall
#define __stdcall
#endif
#endif
