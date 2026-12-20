cmake_minimum_required(VERSION 3.20)
project(holyWisp VERSION 0.5.6 LANGUAGES C)

# Options ------------------------------------------------------------------------------------
option(HW_WERROR "Treat warnings as errors" ON)
option(HW_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(HW_BUILD_TESTS "Build the test binaries" ON)
option(HW_HARDEN "Exploit mitigations in optimised builds: a stack protector, and on Linux FORTIFY, PIE and full RELRO" ON)
option(HW_TRANSPARENT_CURL "Enable libcurl HTTP/3+HTTP/2+HTTP/1.1 engine for transparent HTTP/S streams" ON)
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
# (HW_PLATFORM_SERVER_*): Linux's crypt(3) is libcrypt, which holywisp-client must not need.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(HW_PLATFORM_SOURCES src/common/loop_epoll.c src/common/sys_linux.c)
  set(HW_PLATFORM_LIBS util) # forkpty(3) for Twisp (in libc itself since glibc 2.34)
  set(HW_PLATFORM_SERVER_SOURCES src/common/sys_linux_crypt.c src/common/sandbox_linux.c)
  set(HW_PLATFORM_SERVER_LIBS crypt) # crypt(3) for password hashes
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(HW_PLATFORM_SOURCES src/common/loop_kqueue.c src/common/sys_darwin.c)
  set(HW_PLATFORM_LIBS "") # both are in libSystem
  # Strict C11 hides everything that is not ISO C or POSIX unless this is defined.
  target_compile_definitions(hw_flags INTERFACE _DARWIN_C_SOURCE)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  # Windows has a third part: the POSIX socket calls themselves (src/compat/win32), as headers
  # under the names POSIX gives them, so that no other source file knows it is not on POSIX.
  # They have to come before the toolchain's own, which some of them wrap.
  set(HW_PLATFORM_SOURCES src/common/loop_select.c src/common/sys_win32.c src/compat/win32/posix.c)
  set(HW_PLATFORM_LIBS ws2_32 winmm) # winmm: timeBeginPeriod, in posix.c
  set(HW_PLATFORM_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/compat/win32) # hw_w32.h, for the three files above
  target_include_directories(hw_flags BEFORE INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/compat/win32/include)
  # gmtime_r and friends are declared only when asked for.
  target_compile_definitions(hw_flags INTERFACE WIN32_LEAN_AND_MEAN NOMINMAX _POSIX_THREAD_SAFE_FUNCTIONS=200112L)
else()
  message(FATAL_ERROR "holyWisp builds on Linux, macOS and Windows; ${CMAKE_SYSTEM_NAME} has no loop backend or sys.h")
endif()
target_compile_options(hw_flags INTERFACE
  -Wall -Wextra -Wpedantic
  -Wshadow -Wvla -Wstrict-prototypes -Wmissing-prototypes
  -Wpointer-arith -Wwrite-strings -Wundef
  -Wno-unused-parameter
  -fno-common
)
if(HW_WERROR)
  target_compile_options(hw_flags INTERFACE -Werror)
endif()
if(HW_VERSION_SUFFIX)
  target_compile_definitions(hw_flags INTERFACE HW_VERSION_SUFFIX="${HW_VERSION_SUFFIX}")
endif()
if(HW_SANITIZE)
  target_compile_options(hw_flags INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(hw_flags INTERFACE -fsanitize=address,undefined)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  target_compile_options(hw_flags INTERFACE -O3)
  if(NOT CMAKE_CROSSCOMPILING)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT HW_IPO_OK OUTPUT HW_IPO_ERR)
    if(HW_IPO_OK)
      set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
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

    target_compile_options(hw_flags INTERFACE -fstack-protector-strong)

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
    target_compile_options(hw_flags INTERFACE -fstack-protector-strong)
  endif()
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
  src/common/log.c
  src/common/loop.c
  src/common/map.c
  src/common/net.c
  src/common/reputation.c
  src/common/resolver.c
  src/common/sha1.c
  src/common/sha512.c
  src/common/smap.c
  src/common/hosts.c
  src/common/thttp.c
  src/common/warp.c
  src/common/wisp.c
  src/common/ws.c
  ${HW_PLATFORM_SOURCES}
)
target_include_directories(holywisp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(holywisp PRIVATE ${HW_PLATFORM_INCLUDES})
target_link_libraries(holywisp PUBLIC hw_flags Threads::Threads ${HW_PLATFORM_LIBS})

# The WebTransport stack (docs/webtransport.md), one library per layer, each linking only the
# ones below it, so that a unit test of one layer builds and runs whatever state the layers above
# it are in. ----------------------------------------------------------------------------------
add_library(hw_crypto_sym STATIC src/common/sha256.c src/common/aead.c)
target_link_libraries(hw_crypto_sym PUBLIC holywisp)
add_library(hw_crypto_asym STATIC src/common/x25519.c src/common/p256.c src/common/cert.c)
target_link_libraries(hw_crypto_asym PUBLIC hw_crypto_sym)
add_library(hw_tls STATIC src/quic/tls13.c)
target_link_libraries(hw_tls PUBLIC hw_crypto_asym)
add_library(hw_quic_wire STATIC src/quic/quic_wire.c)
target_link_libraries(hw_quic_wire PUBLIC hw_crypto_sym)
target_include_directories(hw_quic_wire PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/quic)
add_library(hw_quic STATIC src/quic/quic.c src/quic/quic_frame.c src/quic/quic_recovery.c src/quic/quic_stream.c)
target_link_libraries(hw_quic PUBLIC hw_quic_wire hw_tls)
add_library(hw_wt STATIC src/quic/webtransport.c src/quic/h3.c src/quic/qpack.c)
target_link_libraries(hw_wt PUBLIC hw_quic)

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
  src/apps/estrogen_gate.c
  src/apps/holyunblocker.c
  src/apps/npm_registry.c
  src/apps/powermouse.c
  src/apps/stomp.c
  src/apps/vault.c
  src/apps/vault_api.c
  src/apps/vault_auth.c
  src/apps/vault_webauthn.c
  src/apps/vault_org.c
  src/apps/vault_db.c
  src/apps/wispbaby.c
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
  src/server/ffi.c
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
  src/npm/cf_pages.c
  src/npm/pm_site.c
  src/npm/self_update.c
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
target_include_directories(holywisp-server PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

add_executable(holywisp-bin src/server/main.c)
set_target_properties(holywisp-bin PROPERTIES OUTPUT_NAME holywisp ENABLE_EXPORTS ON)
target_link_libraries(holywisp-bin PRIVATE holywisp-server)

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
  hw_unit_test(test_quic_wire hw_quic_wire)
  hw_unit_test(test_quic hw_quic)
  hw_unit_test(test_webtransport hw_wt)
  hw_unit_test(test_wt_quic hw_wt)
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
    hw_test(test_sandbox)
    hw_test(test_stomp_edge)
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
  hw_test(test_runtime_ctrl)
  hw_test(test_cdn_cache)
  hw_test(test_edge_defense)
  hw_test(test_edge_dispatch)
  hw_test(test_ffi)
  hw_test(test_hdr_norm)
  hw_test(test_knet_bridge)
  hw_test(test_redis_cert)
  hw_test(test_reviq_cf)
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
  hw_test(test_reputation)
  hw_test(test_e2e)
  hw_test(test_e2e_wt)
  hw_test(test_security)
  hw_test(test_abuse)
  hw_test(test_flow)
  hw_test(test_vlan)
  hw_test(test_client)
  # Measures how long the client waits, against a fake server on its own thread.
  set_tests_properties(test_client PROPERTIES RUN_SERIAL ON)
endif()

install(TARGETS holywisp-bin RUNTIME DESTINATION bin)
