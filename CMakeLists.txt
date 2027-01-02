cmake_minimum_required(VERSION 3.20)
project(holyWisp VERSION 0.5.15 LANGUAGES C)

# Options ------------------------------------------------------------------------------------
option(HW_WERROR "Treat warnings as errors" ON)
option(HW_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(HW_BUILD_TESTS "Build the test binaries" ON)
option(HW_HARDEN "Exploit mitigations in optimised builds: a stack protector, and on Linux FORTIFY, PIE and full RELRO" ON)
option(HW_TRANSPARENT_CURL "Enable libcurl HTTP/3+HTTP/2+HTTP/1.1 engine for transparent HTTP/S streams" ON)
option(HW_WITH_LUAU_UPSTREAM "Build with Roblox's upstream Luau C++17 compiler and VM" ON)
set(HW_VERSION_SUFFIX "" CACHE STRING "Appended to the reported version, e.g. +<commit>")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

# Warnings: STYLE.md "Language and portability". -------------------------------------------
add_library(hw_flags INTERFACE)
target_compile_definitions(hw_flags INTERFACE _GNU_SOURCE)
# Linux is the platform; macOS is a development port (include/holywisp/sys.h). Each has its own
# loop backend and its own half of sys.h, chosen here and nowhere else. What of that half only
# the server calls and needs a library for goes into the server's library alone
# (HW_PLATFORM_SERVER_*): Linux resolves crypt(3) at runtime via dlopen/dlsym so holywisp
# has no link-time dependency on libcrypt.so.1 (removed on glibc 2.34+ distros such as Fedora 44).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(HW_PLATFORM_SOURCES src/common/loop_epoll.c src/common/sys_linux.c)
  set(HW_PLATFORM_LIBS util rt) # forkpty(3) and shm_open(3) (in libc since glibc 2.34)
  set(HW_PLATFORM_SERVER_SOURCES src/common/sys_linux_crypt.c src/common/sandbox_linux.c)
  set(HW_PLATFORM_SERVER_LIBS "") # crypt(3) is resolved at runtime in sys_linux_crypt.c
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(HW_PLATFORM_SOURCES src/common/loop_kqueue.c src/common/sys_darwin.c)
  set(HW_PLATFORM_LIBS "") # both are in libSystem
  set(HW_PLATFORM_SERVER_SOURCES src/common/sandbox_stub.c)
  # Strict C11 hides everything that is not ISO C or POSIX unless this is defined.
  target_compile_definitions(hw_flags INTERFACE _DARWIN_C_SOURCE)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  # Windows has a third part: the POSIX socket calls themselves (src/compat/win32), as headers
  # under the names POSIX gives them, so that no other source file knows it is not on POSIX.
  # They have to come before the toolchain's own, which some of them wrap.
  set(HW_PLATFORM_SOURCES src/common/loop_select.c src/common/sys_win32.c src/compat/win32/posix.c src/compat/win32/stubs.c)
  set(HW_PLATFORM_SERVER_SOURCES src/common/sandbox_stub.c)
  set_source_files_properties(src/compat/win32/posix.c src/compat/win32/stubs.c PROPERTIES COMPILE_DEFINITIONS HW_W32_NO_MACROS)
  set(HW_PLATFORM_LIBS ws2_32 winmm) # winmm: timeBeginPeriod, in posix.c
  set(HW_PLATFORM_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/compat/win32) # hw_w32.h, for the three files above
  target_include_directories(hw_flags BEFORE INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/compat/win32/include)
  # read, write, close and the socket calls are object-like macros there; every file has to see them,
  # or a struct member of the same name (conn->close) would be spelled two ways.
  target_compile_options(hw_flags INTERFACE "SHELL:-include unistd.h" "SHELL:-include sys/socket.h")
  # gmtime_r and friends are declared only when asked for.
  target_compile_definitions(hw_flags INTERFACE WIN32_LEAN_AND_MEAN NOMINMAX _POSIX_THREAD_SAFE_FUNCTIONS=200112L)
else()
  message(FATAL_ERROR "holyWisp builds on Linux, macOS and Windows; ${CMAKE_SYSTEM_NAME} has no loop backend or sys.h")
endif()
target_compile_options(hw_flags INTERFACE
  $<$<COMPILE_LANGUAGE:C>:-Wall>
  $<$<COMPILE_LANGUAGE:C>:-Wextra>
  $<$<COMPILE_LANGUAGE:C>:-Wpedantic>
  $<$<COMPILE_LANGUAGE:C>:-Wshadow>
  $<$<COMPILE_LANGUAGE:C>:-Wvla>
  $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>
  $<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>
  $<$<COMPILE_LANGUAGE:C>:-Wpointer-arith>
  $<$<COMPILE_LANGUAGE:C>:-Wwrite-strings>
  $<$<COMPILE_LANGUAGE:C>:-Wundef>
  $<$<COMPILE_LANGUAGE:C>:-Wno-unused-parameter>
  $<$<COMPILE_LANGUAGE:C>:-fno-common>
)
if(HW_WERROR)
  target_compile_options(hw_flags INTERFACE -Werror)
endif()
target_compile_definitions(hw_flags INTERFACE HW_VERSION="${PROJECT_VERSION}" HW_CMAKE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(HW_VERSION_SUFFIX)
  target_compile_definitions(hw_flags INTERFACE HW_VERSION_SUFFIX="${HW_VERSION_SUFFIX}")
endif()
if(HW_SANITIZE)
  target_compile_options(hw_flags INTERFACE $<$<COMPILE_LANGUAGE:C>:-fsanitize=address,undefined;-fno-omit-frame-pointer>)
  target_link_options(hw_flags INTERFACE -fsanitize=address,undefined)
endif()
option(HW_LTO "Enable interprocedural optimization (LTO) in Release builds (pass -DHW_LTO=OFF on GCC 14.2.0 if lto1 hits zstd ICE)" ON)
# Bound LTO and link-pool parallelism so GCC -flto=auto never fans out across every core
# on a shared host regardless of cmake --build -j. Precedence matches hw_ci_resolve_jobs():
# explicit -DHW_LTO_JOBS, else CTEST_PARALLEL_LEVEL, else HOLYWISP_BUILD_JOBS, else min(nproc, 8).
set(HW_LTO_JOBS "" CACHE STRING "Max LTO worker jobs (bounded to [1, 16]; default from CTEST_PARALLEL_LEVEL/HOLYWISP_BUILD_JOBS/min(nproc,8))")
if(NOT HW_LTO_JOBS MATCHES "^[0-9]+$" OR HW_LTO_JOBS LESS 1)
  if(DEFINED ENV{CTEST_PARALLEL_LEVEL} AND "$ENV{CTEST_PARALLEL_LEVEL}" MATCHES "^[0-9]+$" AND "$ENV{CTEST_PARALLEL_LEVEL}" GREATER 0)
    set(_hw_lto_jobs "$ENV{CTEST_PARALLEL_LEVEL}")
  elseif(DEFINED ENV{HOLYWISP_BUILD_JOBS} AND "$ENV{HOLYWISP_BUILD_JOBS}" MATCHES "^[0-9]+$" AND "$ENV{HOLYWISP_BUILD_JOBS}" GREATER 0)
    set(_hw_lto_jobs "$ENV{HOLYWISP_BUILD_JOBS}")
  else()
    include(ProcessorCount)
    ProcessorCount(_hw_nproc)
    if(NOT _hw_nproc OR _hw_nproc LESS 1)
      set(_hw_nproc 4)
    endif()
    if(_hw_nproc GREATER 8)
      set(_hw_lto_jobs 8)
    else()
      set(_hw_lto_jobs "${_hw_nproc}")
    endif()
  endif()
else()
  set(_hw_lto_jobs "${HW_LTO_JOBS}")
endif()
if(_hw_lto_jobs GREATER 16)
  set(_hw_lto_jobs 16)
endif()
if(_hw_lto_jobs LESS 1)
  set(_hw_lto_jobs 1)
endif()
set(HW_LTO_JOBS "${_hw_lto_jobs}" CACHE STRING "Max LTO worker jobs (bounded to [1, 16])" FORCE)
target_compile_definitions(hw_flags INTERFACE HW_LTO_JOBS=${HW_LTO_JOBS})

if(CMAKE_GENERATOR MATCHES "Ninja")
  set(_hw_link_pool_jobs 2)
  if(HW_LTO_JOBS LESS 2)
    set(_hw_link_pool_jobs 1)
  endif()
  set_property(GLOBAL APPEND PROPERTY JOB_POOLS "hw_link=${_hw_link_pool_jobs}")
  set(CMAKE_JOB_POOL_LINK hw_link)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  target_compile_options(hw_flags INTERFACE $<$<COMPILE_LANGUAGE:C>:-O3>)
  if(HW_LTO AND NOT CMAKE_CROSSCOMPILING)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT HW_IPO_OK OUTPUT HW_IPO_ERR)
    if(HW_IPO_OK)
      set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
      if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # Override CMake's -flto=auto so GCC lto-wrapper stays bounded to HW_LTO_JOBS.
        target_link_options(hw_flags INTERFACE "-flto=${HW_LTO_JOBS}")
      endif()
    endif()
  endif()
endif()

# Exploit mitigations. --------------------------------------------------------------------------
# The server parses bytes from anybody, so an optimised build is made the way distributions make
# theirs. Debug and sanitizer builds are left exactly as they were: ASan has its own interceptors
# and FORTIFY needs optimisation.
#   -fstack-protector-strong  a canary in every function that has an array or takes an address.
#   _FORTIFY_SOURCE=2         glibc's checked memcpy/strcpy/snprintf/read where the compiler
#                             knows the size of the destination. musl has no such headers, so
#                             the static npm binaries (node/scripts/build.mjs) gain nothing from
#                             it; defining it there is harmless.
#   PIE                       so the kernel can randomise where the executable is mapped. The
#                             compile half (-fPIE) is CMAKE_POSITION_INDEPENDENT_CODE above; the
#                             link half (-pie) is only passed once check_pie_supported() has run
#                             (CMP0083). With zig and a musl target that makes a static PIE.
#   -z relro -z now           relocations resolved at start and the GOT read-only after it.
#                             glibc's loader does the protecting; musl's static start-up code
#                             does not, so in the static npm binaries the segment is marked
#                             but stays writable (there is no lazy binding in them to abuse).
# All four are for Linux. The other linkers do not take the ELF flags and do not need them: a
# Mach-O executable is position-independent as it is, and a PE one is relocatable (ASLR) as lld
# links it. macOS gets the canary, which Apple's own clang turns on by default and zig's does
# not, and has FORTIFY from its headers already. Windows is left alone: MinGW's canary and its
# FORTIFY both rest on libssp, which nothing here has run.
if(HW_HARDEN AND NOT HW_SANITIZE AND CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(CheckCSourceCompiles)
    include(CheckPIESupported)

    target_compile_options(hw_flags INTERFACE $<$<COMPILE_LANGUAGE:C>:-fstack-protector-strong>)

    # Ubuntu's compilers define _FORTIFY_SOURCE themselves when optimising, and distribution
    # flags (%cmake, dpkg-buildflags) put it on the command line, often at level 3. A second
    # definition is a "redefined" warning, which -Werror makes fatal, and would lower theirs:
    # only define it when nothing has. Asked again at every configure, because CMAKE_C_FLAGS
    # may have changed since the last one.
    unset(HW_FORTIFY_PRESET CACHE)
    set(CMAKE_REQUIRED_FLAGS "-O2")
    check_c_source_compiles("
#ifndef _FORTIFY_SOURCE
#error nothing defined it
#endif
int main(void) { return 0; }
" HW_FORTIFY_PRESET)
    unset(CMAKE_REQUIRED_FLAGS)
    if(NOT HW_FORTIFY_PRESET)
      target_compile_definitions(hw_flags INTERFACE _FORTIFY_SOURCE=2)
    endif()

    check_pie_supported(OUTPUT_VARIABLE HW_PIE_OUTPUT LANGUAGES C)
    if(NOT CMAKE_C_LINK_PIE_SUPPORTED)
      message(WARNING "holyWisp: this toolchain cannot link a position-independent executable; "
                      "the binaries will load at a fixed address.\n${HW_PIE_OUTPUT}")
    endif()

    target_link_options(hw_flags INTERFACE -Wl,-z,relro,-z,now)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_compile_options(hw_flags INTERFACE $<$<COMPILE_LANGUAGE:C>:-fstack-protector-strong>)
  endif()
endif()

# Optional GAS assembly kernels (x86-64 Linux; AArch64 Linux ELF and macOS Mach-O).
set(HW_X64_LINUX_ASM OFF)
set(HW_ARM64_ASM OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  enable_language(ASM)
  set(HW_X64_LINUX_ASM ON)
elseif((CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin") AND
       CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
  enable_language(ASM)
  set(HW_ARM64_ASM ON)
endif()

set(HW_ASM_COMMON_SOURCES "")
set(HW_ASM_CRYPTO_SYM_SOURCES "")
set(HW_ASM_CRYPTO_ASYM_SOURCES "")
set(HW_ASM_QUIC_WIRE_SOURCES "")
if(HW_X64_LINUX_ASM)
  set(HW_ASM_COMMON_SOURCES
    src/common/asm/ws_unmask_x64.S
    src/common/asm/http_scan_x64.S
    src/common/asm/sha1_x64.S
    src/common/asm/sha512_x64.S
    src/common/asm/blake2b_x64.S
    src/common/asm/base64_x64.S
    src/common/asm/ed25519_x64.S
  )
  set(HW_ASM_CRYPTO_SYM_SOURCES
    src/common/asm/aes_gcm_vaes_x64.S
    src/common/asm/aes256_gcm_vaes_x64.S
    src/common/asm/chacha20_poly1305_x64.S
    src/common/asm/sha256_shani_x64.S
  )
  set(HW_ASM_CRYPTO_ASYM_SOURCES
    src/common/asm/x25519_x64.S
    src/common/asm/p256_x64.S
    src/common/asm/mlkem768_x64.S
  )
  set(HW_ASM_QUIC_WIRE_SOURCES src/common/asm/quic_varint_x64.S)
elseif(HW_ARM64_ASM)
  set(HW_ASM_COMMON_SOURCES
    src/common/asm/ws_unmask_arm64.S
    src/common/asm/http_scan_arm64.S
    src/common/asm/sha1_arm64.S
    src/common/asm/sha512_arm64.S
    src/common/asm/blake2b_arm64.S
    src/common/asm/base64_arm64.S
    src/common/asm/ed25519_arm64.S
  )
  set(HW_ASM_CRYPTO_SYM_SOURCES
    src/common/asm/aes_gcm_arm64.S
    src/common/asm/aes256_gcm_arm64.S
    src/common/asm/chacha20_poly1305_arm64.S
    src/common/asm/sha256_arm64.S
  )
  set(HW_ASM_CRYPTO_ASYM_SOURCES
    src/common/asm/x25519_arm64.S
    src/common/asm/p256_arm64.S
    src/common/asm/mlkem768_arm64.S
  )
  set(HW_ASM_QUIC_WIRE_SOURCES src/common/asm/quic_varint_arm64.S)
endif()

# libholywisp: everything the server, client and tests share. ------------------------------
add_library(holywisp STATIC
  src/common/base64.c
  src/common/blake2b.c
  src/common/buf.c
  src/common/dns.c
  src/common/ed25519_verify.c
  src/common/filter.c
  src/common/limits.c
  src/common/localhost_dns.c
  src/common/log.c
  src/common/loop.c
  src/common/map.c
  src/common/net.c
  src/common/reputation.c
  src/common/resolver.c
  src/common/sha1.c
  src/common/sha512.c
  src/common/shm_arena.c
  src/common/smap.c
  src/common/hosts.c
  src/common/thttp.c
  src/common/warp.c
  src/common/wisp.c
  src/common/ws.c
  ${HW_ASM_COMMON_SOURCES}
  ${HW_PLATFORM_SOURCES}
)
target_include_directories(holywisp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(holywisp PRIVATE ${HW_PLATFORM_INCLUDES})
target_link_libraries(holywisp PUBLIC hw_flags Threads::Threads ${HW_PLATFORM_LIBS})

# The WebTransport stack (docs/webtransport.md), one library per layer, each linking only the
# ones below it, so that a unit test of one layer builds and runs whatever state the layers above
# it are in. ----------------------------------------------------------------------------------
add_library(hw_crypto_sym STATIC src/common/sha256.c src/common/aead.c src/common/aead_aes256.c ${HW_ASM_CRYPTO_SYM_SOURCES})
target_link_libraries(hw_crypto_sym PUBLIC holywisp)
add_library(hw_crypto_asym STATIC src/common/x25519.c src/common/p256.c src/common/cert.c src/common/mlkem768.c ${HW_ASM_CRYPTO_ASYM_SOURCES})
target_link_libraries(hw_crypto_asym PUBLIC hw_crypto_sym)
set(HW_TLS_SOURCES src/quic/tls13.c)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
  list(APPEND HW_TLS_SOURCES src/quic/tls13_tcp.c)
endif()
add_library(hw_tls STATIC ${HW_TLS_SOURCES})
target_link_libraries(hw_tls PUBLIC hw_crypto_asym)
add_library(hw_quic_wire STATIC src/quic/quic_wire.c ${HW_ASM_QUIC_WIRE_SOURCES})
target_link_libraries(hw_quic_wire PUBLIC hw_crypto_sym)
target_include_directories(hw_quic_wire PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/quic)
add_library(hw_quic STATIC src/quic/quic.c src/quic/quic_frame.c src/quic/quic_recovery.c src/quic/quic_stream.c)
target_link_libraries(hw_quic PUBLIC hw_quic_wire hw_tls)
add_library(hw_wt STATIC src/quic/webtransport.c src/quic/h3.c src/quic/qpack.c)
target_link_libraries(hw_wt PUBLIC hw_quic)

# Upstream Roblox Luau (luau-lang/luau) C++17 runtime + C11 extern "C" bridge. --------------
set(HW_LUAU_UPSTREAM_ACTIVE OFF)
if(HW_WITH_LUAU_UPSTREAM AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/VM/include/lua.h")
  include(CheckLanguage)
  check_language(CXX)
  if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
    set(HW_LUAU_UPSTREAM_ACTIVE ON)
  else()
    message(STATUS "holyWisp: no C++ compiler found; falling back to C11 Luau-subset VM")
  endif()
endif()

if(HW_LUAU_UPSTREAM_ACTIVE)
  file(GLOB HW_LUAU_UPSTREAM_SOURCES
    src/engine/luau_upstream/Common/src/*.cpp
    src/engine/luau_upstream/Ast/src/*.cpp
    src/engine/luau_upstream/Bytecode/src/*.cpp
    src/engine/luau_upstream/Compiler/src/*.cpp
    src/engine/luau_upstream/VM/src/*.cpp
  )
  add_library(holywisp-luau-upstream STATIC ${HW_LUAU_UPSTREAM_SOURCES})
  set_target_properties(holywisp-luau-upstream PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
  )
  target_include_directories(holywisp-luau-upstream
    PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/Common/include
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/Ast/include
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/Bytecode/include
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/Compiler/include
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/VM/include
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/Compiler/src
      ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/luau_upstream/VM/src
  )
  # Third-party upstream Luau code: suppress upstream warnings while keeping holyWisp strict.
  target_compile_options(holywisp-luau-upstream PRIVATE -w)
  if(HW_SANITIZE)
    target_compile_options(holywisp-luau-upstream PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  endif()

  add_library(holywisp-luau STATIC src/engine/luau_bridge.cpp)
  set_target_properties(holywisp-luau PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
  )
  target_include_directories(holywisp-luau PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/engine)
  target_link_libraries(holywisp-luau PRIVATE holywisp-luau-upstream)
  target_compile_options(holywisp-luau PRIVATE -Wall -Wextra -Wno-unused-parameter)
  if(HW_WERROR)
    target_compile_options(holywisp-luau PRIVATE -Werror)
  endif()
  if(HW_SANITIZE)
    target_compile_options(holywisp-luau PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(holywisp-luau INTERFACE -fsanitize=address,undefined)
  endif()
  set(HW_LUAU_SERVER_SOURCES "")
else()
  set(HW_LUAU_SERVER_SOURCES src/engine/luau_vm.c)
endif()

# libholywisp-server: the server as a library (the binary and the e2e test both link it). ---
# Embed the browser client (examples/wisp-webclient.html) into the server so it can be served on
# GET / with no on-disk asset. Regenerated whenever the HTML changes.
set(HW_WEBCLIENT_SRC ${CMAKE_CURRENT_SOURCE_DIR}/examples/wisp-webclient.html)
set(HW_WEBCLIENT_HDR ${CMAKE_CURRENT_BINARY_DIR}/generated/holywisp_webclient.h)
add_custom_command(
  OUTPUT ${HW_WEBCLIENT_HDR}
  COMMAND ${CMAKE_COMMAND} -DINPUT=${HW_WEBCLIENT_SRC} -DOUTPUT=${HW_WEBCLIENT_HDR}
          -DSYMBOL=hw_webclient_html -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
  DEPENDS ${HW_WEBCLIENT_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
  COMMENT "Embedding wisp-webclient.html"
  VERBATIM)

add_library(holywisp-server STATIC
  src/apps/almond_proxy.c
  src/apps/captcha_app.c
  src/apps/captcha_challenge.c
  src/apps/captcha_conveyor.c
  src/apps/captcha_gen.c
  src/apps/ci.c
  src/apps/estrogen_email.c
  src/apps/estrogen_gate.c
  src/apps/holyunblocker.c
  src/apps/npm_registry.c
  src/apps/powermouse.c
  src/apps/rcc_place_xml.c
  src/apps/rcc_motion.c
  src/apps/rcc_rooms.c
  src/apps/rcc_rooms_aoi.c
  src/engine/lobby_orch.c
  src/apps/roblox_accounts.c
  src/apps/roblox_admin.c
  src/apps/roblox_archive.c
  src/apps/roblox_asset_auth.c
  src/apps/roblox_blkstream.c
  src/apps/roblox_catalog.c
  src/apps/roblox_catalog_seed.c
  src/apps/roblox_creator.c
  src/apps/roblox_fetch.c
  src/apps/roblox_market.c
  src/apps/roblox_tix.c
  src/apps/roblox_toolbox.c
  src/apps/roblox_web.c
  src/apps/roblox_portal.c
  src/apps/roblox_trending.c
  src/apps/roblox_krunk.c
  src/apps/roblox_hwpk_serve.c
  src/apps/roblox_health.c
  src/apps/roblox_api_compat.c
  src/apps/roblox_voice.c
  src/apps/roblox_party.c
  src/apps/roblox_omni_bundle.c
  src/apps/roblox_framework.c
  src/apps/stomp.c
  src/apps/vault.c
  src/apps/vault_api.c
  src/apps/vault_auth.c
  src/apps/vault_webauthn.c
  src/apps/vault_org.c
  src/apps/vault_db.c
  src/apps/wispbaby.c
  src/engine/physics.c
  ${HW_LUAU_SERVER_SOURCES} src/engine/luau_roblox_api.c
  src/engine/legacy_client.c
  src/engine/hwpk.c
  src/engine/studio_parity.c
  src/npm_core/cas.c
  src/npm_core/packument_bin.c
  src/npm_core/semver.c
  src/npm_core/sri.c
  src/npm_core/tar_gz.c
  src/server/acme_client.c
  src/server/app_registry.c
  src/server/app_pools.c
  src/server/runtime_ctrl.c
  src/server/asset_cache.c
  src/server/auth.c
  src/server/bake.c
  src/server/bundler.c
  src/server/tsx.c
  src/server/byod_router.c
  src/server/cdn_cache.c
  src/server/cf_ips.c
  src/server/config.c
  src/server/dev_hmr.c
  src/server/dos_shield.c
  src/server/edge_dispatch.c
  src/server/ext_dnr.c
  src/server/ext_runtime.c
  src/server/ffi.c
  src/server/fingerprint.c
  src/server/git_sync.c
  src/server/hdr_norm.c
  src/server/knet_bridge.c
  src/server/nextjs.c
  src/server/js_host.c
  src/server/stomp_edge.c
  src/server/worktree_watch.c
  src/server/nginx_conf.c
  src/server/redis_cert.c
  src/server/reviq.c
  src/server/rproxy.c
  src/server/stream_sni.c
  src/server/tls_edge_bridge.c
  src/server/tls_tcp.c
  src/server/upstream.c
  src/server/vendor_assets.c
  src/server/vlan.c
  src/server/conn.c
  src/server/egress.c
  src/server/proxy.c
  src/server/server.c
  src/server/holt_guard.c
  src/server/site.c
  src/server/stats.c
  src/server/stream.c
  src/server/thttp.c
  src/server/twisp.c
  src/server/wt_listener.c
  src/npm/lock_v3.c
  src/npm/resolver.c
  src/npm/materialize.c
  src/npm/scripts.c
  src/npm/commands.c
  src/npm/workspace.c
  src/npm/cf_pages.c
  src/npm/pm_site.c
  src/npm/self_update.c
  src/npm/cold_copy.c
  src/npm/doctor.c
  src/npm/edge_cli.c
  src/npm/edge_tui.c
  src/env/env_capacity.c
  src/env/env_cli.c
  src/env/env_net.c
  src/env/env_overlay.c
  src/env/env_pool.c
  src/env/env_profile.c
  src/env/env_registry.c
  src/env/env_sandbox.c
  src/env/env_ssh.c
  src/mcp/hw_ci.c
  src/mcp/hw_ci_bench.c
  src/mcp/hw_ci_ghapp.c
  src/mcp/hw_cli_tui.c
  src/mcp/hw_mcp.c
  src/mcp/hw_mdn.c
  src/mcp/hw_node_docs.c
  src/mcp/hw_ops_backup.c
  src/mcp/hw_ops_captcha.c
  src/mcp/hw_ops_cf.c
  src/mcp/hw_ops_config.c
  src/mcp/hw_ops_deploy.c
  src/mcp/hw_ops_dev.c
  src/mcp/hw_ops_env.c
  src/mcp/hw_ops_filter.c
  src/mcp/hw_ops_libs.c
  src/mcp/hw_ops_npm.c
  src/mcp/hw_ops_ops.c
  src/mcp/hw_ops_roblox_api.c
  src/mcp/hw_ops_roblox_studio.c
  src/mcp/hw_ops_service.c
  src/mcp/hw_ops_test.c
  src/mcp/hw_ops_worktree.c
  src/ops/hw_top.c
  src/mcp/hw_roblox_docs.c
  ${HW_PLATFORM_SERVER_SOURCES}
  ${HW_WEBCLIENT_HDR}
)
if(NOT CMAKE_CROSSCOMPILING)
  find_package(OpenSSL QUIET)
endif()
if(OpenSSL_FOUND)
  target_link_libraries(holywisp-server PUBLIC holywisp hw_wt OpenSSL::SSL OpenSSL::Crypto ${HW_PLATFORM_SERVER_LIBS})
  target_compile_definitions(holywisp-server PUBLIC HW_HAVE_OPENSSL=1)
else()
  target_link_libraries(holywisp-server PUBLIC holywisp hw_wt ${HW_PLATFORM_SERVER_LIBS})
endif()
option(HW_CURL_STATIC "Link libcurl directly instead of loading it on demand with dlopen" OFF)
if(HW_TRANSPARENT_CURL)
  if(HW_CURL_INCLUDE_DIR AND HW_CURL_LIBS)
    target_include_directories(holywisp-server PUBLIC ${HW_CURL_INCLUDE_DIR})
    target_link_libraries(holywisp-server PUBLIC ${HW_CURL_LIBS})
    target_compile_definitions(holywisp-server PUBLIC HW_HAVE_CURL=1 HW_CURL_STATIC=1 CURL_STATICLIB)
  elseif(NOT CMAKE_CROSSCOMPILING)
    find_package(CURL QUIET)
    if(CURL_FOUND)
      if(HW_CURL_STATIC OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(holywisp-server PUBLIC CURL::libcurl)
        target_compile_definitions(holywisp-server PUBLIC HW_HAVE_CURL=1 HW_CURL_STATIC=1)
      else()
        # Load libcurl on demand via dlopen so binaries with transparent-domain disabled do not
        # pull 30+ transitive TLS/HTTP shared libraries (~11 MiB RSS) into every process.
        target_include_directories(holywisp-server PUBLIC ${CURL_INCLUDE_DIRS})
        if(CMAKE_DL_LIBS)
          target_link_libraries(holywisp-server PUBLIC ${CMAKE_DL_LIBS})
        endif()
        target_compile_definitions(holywisp-server PUBLIC HW_HAVE_CURL=1 HW_CURL_DLOPEN=1)
      endif()
    endif()
  endif()
endif()
if(CMAKE_DL_LIBS AND NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
  target_link_libraries(holywisp-server PUBLIC ${CMAKE_DL_LIBS})
endif()
if(HW_LUAU_UPSTREAM_ACTIVE)
  target_link_libraries(holywisp-server PUBLIC holywisp-luau)
  target_compile_definitions(holywisp-server PUBLIC HW_WITH_LUAU_UPSTREAM=1)
endif()
if(UNIX AND NOT APPLE)
  target_link_libraries(holywisp-server PUBLIC m)
endif()
target_include_directories(holywisp-server PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

add_executable(holywisp-bin src/server/main.c)
set_target_properties(holywisp-bin PROPERTIES OUTPUT_NAME holywisp ENABLE_EXPORTS ON)
target_link_libraries(holywisp-bin PRIVATE holywisp-server)
if(UNIX AND NOT APPLE)
  target_link_libraries(holywisp-bin PRIVATE m)
endif()
# Force all hw_shm_arena_* symbols into holywisp-bin's dynamic symbol table so RTLD_LOCAL
# modules (libhw_holt.so, libhw_js2wasm.so) can resolve them via dlsym(RTLD_DEFAULT, ...).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_options(holywisp-bin PRIVATE
    -Wl,-u,hw_shm_arena_open
    -Wl,-u,hw_shm_arena_base
    -Wl,-u,hw_shm_arena_size
    -Wl,-u,hw_shm_arena_fd
    -Wl,-u,hw_shm_arena_is_shared
    -Wl,-u,hw_shm_arena_alloc
    -Wl,-u,hw_shm_arena_seal
    -Wl,-u,hw_shm_arena_publish_slot
    -Wl,-u,hw_shm_arena_lookup_slot
    -Wl,-u,hw_shm_arena_close
  )
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  target_link_options(holywisp-bin PRIVATE
    -Wl,-u,_hw_shm_arena_open
    -Wl,-u,_hw_shm_arena_base
    -Wl,-u,_hw_shm_arena_size
    -Wl,-u,_hw_shm_arena_fd
    -Wl,-u,_hw_shm_arena_is_shared
    -Wl,-u,_hw_shm_arena_alloc
    -Wl,-u,_hw_shm_arena_seal
    -Wl,-u,_hw_shm_arena_publish_slot
    -Wl,-u,_hw_shm_arena_lookup_slot
    -Wl,-u,_hw_shm_arena_close
  )
endif()

add_executable(bench_ext_dnr bench/bench_ext_dnr.c)
set_target_properties(bench_ext_dnr PROPERTIES ENABLE_EXPORTS ON)
target_link_libraries(bench_ext_dnr PRIVATE holywisp-server)
target_include_directories(bench_ext_dnr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(bench_asm_perf bench/bench_asm_perf.c)
target_link_libraries(bench_asm_perf PRIVATE hw_quic_wire hw_crypto_asym hw_crypto_sym holywisp)
if(UNIX AND NOT APPLE)
  target_link_libraries(bench_asm_perf PRIVATE m)
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
  add_executable(holywisp-core src/server/core_main.c)
  target_link_libraries(holywisp-core PRIVATE hw_wt)
  target_include_directories(holywisp-core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

if(HW_X64_LINUX_ASM)
  # Freestanding zero-dependency static x86-64 Linux ELF binary (no libc, libgcc, or hw_flags).
  add_executable(holywisp-nano src/nano/start_x64.S src/nano/nano_main.c)
  set_target_properties(holywisp-nano PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE OFF
    INTERPROCEDURAL_OPTIMIZATION OFF
  )
  target_compile_options(holywisp-nano PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-Os>
    $<$<COMPILE_LANGUAGE:C>:-Wall>
    $<$<COMPILE_LANGUAGE:C>:-Wextra>
    $<$<COMPILE_LANGUAGE:C>:-Wpedantic>
    $<$<COMPILE_LANGUAGE:C>:-Wshadow>
    $<$<COMPILE_LANGUAGE:C>:-Wvla>
    $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>
    $<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>
    $<$<COMPILE_LANGUAGE:C>:-Wpointer-arith>
    $<$<COMPILE_LANGUAGE:C>:-Wwrite-strings>
    $<$<COMPILE_LANGUAGE:C>:-Wundef>
    $<$<COMPILE_LANGUAGE:C>:-ffreestanding>
    $<$<COMPILE_LANGUAGE:C>:-fno-stack-protector>
    $<$<COMPILE_LANGUAGE:C>:-fno-builtin>
    $<$<COMPILE_LANGUAGE:C>:-fno-asynchronous-unwind-tables>
    $<$<COMPILE_LANGUAGE:C>:-fno-unwind-tables>
    $<$<COMPILE_LANGUAGE:C>:-ffunction-sections>
    $<$<COMPILE_LANGUAGE:C>:-fdata-sections>
  )
  if(HW_WERROR)
    target_compile_options(holywisp-nano PRIVATE $<$<COMPILE_LANGUAGE:C>:-Werror>)
  endif()
  target_link_options(holywisp-nano PRIVATE
    -nostdlib
    -static
    -Wl,--gc-sections,-s,--build-id=none
  )
endif()

# libholywisp-client + CLI ------------------------------------------------------------------
add_library(holywisp-client STATIC src/client/client.c src/client/wt_client.c)
target_link_libraries(holywisp-client PUBLIC holywisp hw_wt)

# The CLI relays stdin, and waits for it and the socket in one poll(2): not something a Windows
# console can do. The library is built everywhere; the tests use it.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
  add_executable(holywisp-client-bin src/client/main.c)
  set_target_properties(holywisp-client-bin PROPERTIES OUTPUT_NAME holywisp-client)
  target_link_libraries(holywisp-client-bin PRIVATE holywisp-client)
  install(TARGETS holywisp-client-bin RUNTIME DESTINATION bin)
endif()

# Tests --------------------------------------------------------------------------------------
if(HW_BUILD_TESTS)
  enable_testing()
  # The built CLI must report the project version it was configured with, so the number a user sees
  # from `holywisp version` can never drift from CMakeLists.txt (the one place the version lives).
  add_test(NAME binary_reports_project_version COMMAND holywisp-bin version)
  set_tests_properties(binary_reports_project_version PROPERTIES
    PASS_REGULAR_EXPRESSION "holywisp version ${PROJECT_VERSION}([+ \n\r]|$)" TIMEOUT 30)
  function(hw_test name)
    add_executable(${name} tests/${name}.c)
    target_link_libraries(${name} PRIVATE holywisp-server holywisp-client)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
    # The end-to-end suites run a whole server plus client, echo and proxy threads in one process.
    # Under a parallel `ctest -j`, CPU contention starves those threads and their internal timeouts
    # flake. RUN_SERIAL keeps them from competing with the rest of the suite.
    if(${name} STREQUAL test_e2e OR ${name} STREQUAL test_e2e_wt OR ${name} STREQUAL test_security OR
       ${name} STREQUAL test_flow OR ${name} STREQUAL test_abuse OR ${name} STREQUAL test_vlan)
      # 300 s, not 120: test_e2e_wt took 115 s on CI's macOS under the sanitizers.
      set_tests_properties(${name} PROPERTIES RUN_SERIAL ON TIMEOUT 300)
    endif()
  endfunction()
  # A unit test of one layer of the WebTransport stack, linking that layer and nothing above it.
  function(hw_unit_test name)
    add_executable(${name} tests/${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
  endfunction()
  hw_unit_test(test_sha256 hw_crypto_sym)
  hw_unit_test(test_aead hw_crypto_sym)
  hw_unit_test(test_ecc hw_crypto_asym)
  hw_unit_test(test_cert hw_crypto_asym)
  hw_unit_test(test_tls13 hw_tls)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
    hw_unit_test(test_tls13_tcp hw_tls)
  endif()
  hw_unit_test(test_quic_wire hw_quic_wire)
  hw_unit_test(test_quic hw_quic)
  hw_unit_test(test_webtransport hw_wt)
  hw_unit_test(test_wt_quic hw_wt)
  if(HW_X64_LINUX_ASM)
    add_executable(test_nano tests/test_nano.c)
    target_link_libraries(test_nano PRIVATE hw_flags Threads::Threads)
    target_compile_definitions(test_nano PRIVATE NANO_BIN_PATH="$<TARGET_FILE:holywisp-nano>")
    add_dependencies(test_nano holywisp-nano)
    add_test(NAME test_nano COMMAND test_nano)
    set_tests_properties(test_nano PROPERTIES TIMEOUT 60)
  endif()
  hw_test(test_buf)
  hw_test(test_crypto)
  hw_test(test_warp)
  hw_test(test_udp_warp)
  hw_test(test_map)
  hw_test(test_smap)
  hw_test(test_log)
  hw_test(test_net)
  hw_test(test_wisp)
  hw_test(test_thttp)
  hw_test(test_ws)
  hw_test(test_loop)
  hw_test(test_sys)
  # test_poll_us checks <500 us median wakeup lateness and flakes under parallel CTest CPU contention.
  set_tests_properties(test_sys PROPERTIES RUN_SERIAL ON)
  hw_unit_test(test_shm_arena holywisp)
  if(NOT WIN32)
    set_target_properties(test_shm_arena PROPERTIES ENABLE_EXPORTS ON)
    if(CMAKE_DL_LIBS)
      target_link_libraries(test_shm_arena PRIVATE ${CMAKE_DL_LIBS})
    endif()
    add_library(test_shm_arena_plugin SHARED tests/test_shm_arena_plugin.c)
    target_include_directories(test_shm_arena_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(test_shm_arena_plugin PRIVATE hw_flags ${CMAKE_DL_LIBS})
    target_compile_definitions(test_shm_arena PRIVATE
      HW_SHM_PLUGIN_PATH="$<TARGET_FILE:test_shm_arena_plugin>"
    )
    add_dependencies(test_shm_arena test_shm_arena_plugin)
  endif()
  hw_test(test_config)
  if(NOT WIN32)
    hw_test(test_site)
    hw_test(test_holt_guard)
    hw_test(test_nextjs_hmr)
    hw_test(test_js_host)
    hw_test(test_js_host_isolation)
    hw_test(test_npm_core)
    hw_test(test_npm_registry)
    hw_test(test_hnpm)
    hw_test(test_cold_copy)
    hw_test(test_sandbox)
    hw_test(test_stomp_edge)
    find_library(HW_Z_LIB z)
    find_library(HW_BROTLIENC_LIB brotlienc)
    find_library(HW_ZSTD_LIB zstd)
    if(HW_Z_LIB AND HW_BROTLIENC_LIB AND HW_ZSTD_LIB)
      hw_test(test_stomp_c11_routes)
      target_link_libraries(test_stomp_c11_routes PRIVATE ${HW_Z_LIB} ${HW_BROTLIENC_LIB} ${HW_ZSTD_LIB})
    endif()
    hw_test(test_vault)
    hw_test(test_worktree_watch)
    hw_test(test_bundler)
    hw_test(test_git_sync_byod)
    hw_test(test_nginx_conf)
    set_tests_properties(test_nginx_conf PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    hw_test(test_rproxy)
    hw_test(test_vendor_assets)
  endif()
  hw_test(test_app_framework)
  hw_test(test_estrogen_email)
  hw_test(test_almond_proxy)
  if(NOT WIN32)
    add_library(hw_warp_socks5 SHARED src/apps/warp_socks5.c)
    target_include_directories(hw_warp_socks5 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(hw_warp_socks5 PRIVATE holywisp)
    hw_test(test_warp_socks5)
    target_compile_definitions(test_warp_socks5 PRIVATE
      HW_WARP_SOCKS5_SO_DIR="$<TARGET_FILE_DIR:hw_warp_socks5>"
    )
    add_dependencies(test_warp_socks5 hw_warp_socks5)
  endif()
  hw_test(test_ws_app_abi)
  hw_test(test_captcha_app)
  hw_test(test_captcha_challenge)
  hw_test(test_captcha_conveyor)
  hw_test(test_captcha_gen)
  hw_test(test_ext_runtime)
  hw_test(test_runtime_ctrl)
  hw_test(test_cdn_cache)
  hw_test(test_edge_defense)
  hw_test(test_edge_dispatch)
  hw_test(test_ffi)
  hw_test(test_fingerprint)
  hw_test(test_hdr_norm)
  hw_test(test_knet_bridge)
  hw_test(test_physics)
  hw_test(test_rcc_aoi)
  hw_test(test_rcc_motion)
  hw_test(test_rcc_faststart)
  # Its 8-thread concurrent warm create test asserts worst_ms < 5.0 and flakes under parallel CTest CPU contention.
  set_tests_properties(test_rcc_faststart PROPERTIES RUN_SERIAL ON)
  hw_test(test_rcc_equip_regression)
  hw_test(test_rbxl_universal)
  hw_test(test_roblox_admin)
  hw_test(test_roblox_auth)
  hw_test(test_roblox_archive)
  hw_test(test_roblox_hwpk_serve)
  hw_test(test_roblox_trending)
  hw_test(test_roblox_health)
  hw_test(test_roblox_api)
  hw_test(test_roblox_api_compat)
  hw_test(test_roblox_voice)
  hw_test(test_roblox_party)
  hw_test(test_roblox_omni_bundle)
  hw_test(test_roblox_creator)
  hw_test(test_roblox_tix)
  hw_test(test_roblox_toolbox)
  hw_test(test_roblox_framework)
  hw_test(test_lobby_orch)
  hw_test(test_luau_vm)
  hw_test(test_legacy_client)
  hw_test(test_hwpk)
  hw_test(test_redis_cert)
  hw_test(test_reviq_cf)
  hw_test(test_pm_cli_ui)
  hw_test(test_pm_site)
  hw_test(test_doctor)
  hw_test(test_edge_cli)
  hw_test(test_hw_ci)
  hw_test(test_hw_cli_tui)
  hw_test(test_ci_app)
  hw_test(test_ci_bench)
  hw_test(test_ci_ghapp)
  hw_test(test_hw_mcp)
  hw_test(test_parity_tools)
  hw_test(test_hw_ops_config)
  hw_test(test_hw_ops_deploy)
  hw_test(test_hw_ops_service)
  hw_test(test_hw_mdn)
  hw_test(test_hw_node_docs)
  hw_test(test_hw_ops_backup)
  hw_test(test_hw_ops_dev)
  hw_test(test_hw_ops_libs)
  hw_test(test_hw_ops_test)
  hw_test(test_hw_ops_worktree)
  hw_test(test_roblox_docs)
  hw_test(test_hw_ops_captcha)
  hw_test(test_hw_ops_cf)
  hw_test(test_hw_ops_filter)
  hw_test(test_hw_ops_npm)
  hw_test(test_hw_ops_roblox_api)
  add_test(NAME roblox_api_class COMMAND test_hw_ops_roblox_api class)
  add_test(NAME roblox_api_search COMMAND test_hw_ops_roblox_api search)
  add_test(NAME roblox_api_enum COMMAND test_hw_ops_roblox_api enum)
  add_test(NAME roblox_api_wiki COMMAND test_hw_ops_roblox_api wiki)
  add_test(NAME roblox_api_compat_diff COMMAND test_hw_ops_roblox_api compat_diff)
  hw_test(test_hw_ops_roblox_studio)
  hw_test(test_hw_ops_ops)
  hw_test(test_hw_env)
  hw_test(test_env_pool)
  hw_test(test_hw_ops_env)
  hw_test(test_studio_parity)
  if(OpenSSL_FOUND)
    hw_test(test_tls_tcp)
    hw_test(test_acme_client)
    hw_test(test_quic_redis_sni)
  endif()
  # Loads the shipped configs, which live at the repo root.
  set_tests_properties(test_config PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  # holywisp --check-config, the binary itself: the shipped configs would start, and a rule across
  # keys that the parse alone lets through is refused.
  add_test(NAME check_config_shipped
           COMMAND holywisp-bin --config ${CMAKE_CURRENT_SOURCE_DIR}/deploy/holywisp.conf --check-config)
  add_test(NAME check_config_example
           COMMAND holywisp-bin --check-config --config ${CMAKE_CURRENT_SOURCE_DIR}/holywisp.conf.example)
  add_test(NAME check_config_refused COMMAND holywisp-bin --check-config --tcp-warp on)
  set_tests_properties(check_config_refused PROPERTIES PASS_REGULAR_EXPRESSION "configuration refused: tcp-warp needs")
  # A policy file that a start could not load is refused by the check too.
  add_test(NAME check_config_policy_file
           COMMAND holywisp-bin --check-config --policy-file ${CMAKE_CURRENT_BINARY_DIR}/no-such-policy.conf)
  set_tests_properties(check_config_policy_file PROPERTIES PASS_REGULAR_EXPRESSION "configuration refused: policy-file: ")
  hw_test(test_limits)
  hw_test(test_filter)
  hw_test(test_dns)
  hw_test(test_hw_top)
  hw_test(test_localhost_dns)
  hw_test(test_reputation)
  hw_test(test_crypt_runtime)
  hw_test(test_e2e)
  hw_test(test_e2e_wt)
  hw_test(test_security)
  hw_test(test_abuse)
  hw_test(test_flow)
  hw_test(test_vlan)
  hw_test(test_client)
  # Measures how long the client waits, against a fake server on its own thread.
  set_tests_properties(test_client PROPERTIES RUN_SERIAL ON)
  add_executable(test_mem_efficiency tests/test_mem_efficiency.c)
  target_link_libraries(test_mem_efficiency PRIVATE holywisp-server holywisp-client)
  target_include_directories(test_mem_efficiency PRIVATE src tests)
  add_test(NAME test_mem_efficiency COMMAND test_mem_efficiency)
  if(UNIX AND NOT APPLE)
    add_executable(test_luau_lift
      tests/test_luau_lift.c
      src/studio_decomp/luau_bc.c
      src/studio_decomp/luau_lift.c
      src/studio_decomp/luau_print.c
      src/studio_decomp/luau_lift_abi.c
      src/studio_decomp/luau_vm.c)
    target_include_directories(test_luau_lift PRIVATE tests src/studio_decomp)
    target_link_libraries(test_luau_lift PRIVATE m dl)
    add_test(NAME test_luau_lift COMMAND test_luau_lift)
  endif()
endif()

install(TARGETS holywisp-bin RUNTIME DESTINATION bin)
