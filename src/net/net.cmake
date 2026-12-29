# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_library(ng_net STATIC
  src/net/socket_stream.cpp
  src/net/dns_resolver.cpp
  src/net/proxy_tunnel.cpp
  src/net/tls_stream.cpp
  src/net/http_client.cpp
  src/net/ftp_client.cpp
  src/net/html_link_parser.cpp)
target_include_directories(ng_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(ng_net PUBLIC Nuski::core PRIVATE ng_warnings)
if(WIN32)
  target_sources(ng_net PRIVATE src/net/socket_stream_win.cpp src/net/tls_schannel.cpp)
  target_link_libraries(ng_net PRIVATE ws2_32 secur32 crypt32 bcrypt)
else()
  target_sources(ng_net PRIVATE src/net/socket_stream_posix.cpp)
  if(APPLE)
    target_sources(ng_net PRIVATE src/net/tls_macos.mm)
    set_source_files_properties(src/net/tls_macos.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(ng_net PRIVATE "-framework Network" "-framework Security"
      "-framework CoreFoundation" "-framework Foundation")
  else()
    target_sources(ng_net PRIVATE src/net/tls_openssl_dl.cpp)
    target_link_libraries(ng_net PRIVATE ${CMAKE_DL_LIBS} pthread)
  endif()
endif()
ng_assert_no_forbidden_deps(ng_net)
