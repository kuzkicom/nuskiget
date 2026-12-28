# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(spike_store_bench tests/spikes/spike_store_bench.cpp)
target_include_directories(spike_store_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spike_store_bench PRIVATE Nuski::store Nuski::core fg_warnings)
add_test(NAME spike_store_bench COMMAND spike_store_bench)

add_executable(spike_rtt_ioctl tests/spikes/spike_rtt_ioctl.cpp)
target_include_directories(spike_rtt_ioctl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spike_rtt_ioctl PRIVATE fg_warnings)
if(WIN32)
  target_link_libraries(spike_rtt_ioctl PRIVATE ws2_32)
endif()
add_test(NAME spike_rtt_ioctl COMMAND spike_rtt_ioctl)

if(APPLE)
  add_executable(spike_macos_tls tests/spikes/spike_macos_tls.mm)
  target_include_directories(spike_macos_tls PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(spike_macos_tls PRIVATE
    fg_warnings
    "-framework Security"
    "-framework Network"
    "-framework CoreFoundation"
    "-framework Foundation")
  add_test(NAME spike_macos_tls COMMAND spike_macos_tls)
endif()
