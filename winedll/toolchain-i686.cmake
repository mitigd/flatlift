# CMake cross-toolchain for building 32-bit x86 Wine PE32 DLLs for flatlift.
# Forces x87-only (-mno-sse -mno-sse2) so every instruction lifts cleanly.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)

set(CMAKE_C_COMPILER i686-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER i686-w64-mingw32-g++)
set(CMAKE_RC_COMPILER i686-w64-mingw32-windres)
set(CMAKE_AR i686-w64-mingw32-ar)

set(CMAKE_C_FLAGS_INIT "-O2 -mno-sse -mno-sse2 -fno-stack-protector -fno-asynchronous-unwind-tables")
set(CMAKE_CXX_FLAGS_INIT "-O2 -mno-sse -mno-sse2 -fno-stack-protector -fno-exceptions -fno-rtti")
set(CMAKE_C_STANDARD_LIBRARIES "" CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD_LIBRARIES "" CACHE STRING "" FORCE)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
