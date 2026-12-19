cmake_minimum_required(VERSION 3.20)
project(MixSpanNativeHost VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_library(mixspan_miniaudio STATIC ../ThirdParty/miniaudio/miniaudio.c)
target_include_directories(mixspan_miniaudio PUBLIC ../ThirdParty/miniaudio)
add_executable(mixspan-audio-host main.cpp RealtimeMonitor.cpp)
target_link_libraries(mixspan-audio-host PRIVATE mixspan_miniaudio)
target_include_directories(mixspan-audio-host PRIVATE ../Engine ../ThirdParty/miniaudio)
if(APPLE)
  target_sources(mixspan-audio-host PRIVATE DevicesMac.cpp)
  target_link_libraries(mixspan-audio-host PRIVATE "-framework CoreAudio" "-framework CoreFoundation")
elseif(WIN32)
  target_sources(mixspan-audio-host PRIVATE DevicesWindows.cpp)
  target_link_libraries(mixspan-audio-host PRIVATE ole32 uuid propsys)
else()
  target_sources(mixspan-audio-host PRIVATE DevicesLinux.cpp)
  target_link_libraries(mixspan-audio-host PRIVATE dl m)
endif()
if(MSVC)
  target_compile_options(mixspan-audio-host PRIVATE /W4)
else()
  target_compile_options(mixspan-audio-host PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
enable_testing()
add_test(NAME MixSpanHostSelfTest COMMAND mixspan-audio-host --self-test)
add_test(NAME MixSpanNativeDeviceDiscovery COMMAND mixspan-audio-host --list)
add_test(NAME MixSpanDuplexDeviceDiscovery COMMAND mixspan-audio-host --stream-devices)

install(TARGETS mixspan-audio-host RUNTIME DESTINATION bin)


# Portable pure-CPU RTP codec and packet reorder tests.
add_executable(mixspan-rtp-test ../Network/test_rtp.cpp)
target_include_directories(mixspan-rtp-test PRIVATE ../Network)
add_test(NAME MixSpanRtpL16Codec COMMAND mixspan-rtp-test)

# The real-time inter-thread ingress handoff is a bounded SPSC queue.
find_package(Threads REQUIRED)
add_executable(mixspan-rtp-spsc-test ../Network/test_spsc.cpp)
target_include_directories(mixspan-rtp-spsc-test PRIVATE ../Network)
target_link_libraries(mixspan-rtp-spsc-test PRIVATE Threads::Threads)
add_test(NAME MixSpanRtpSpscTransportHandoff COMMAND mixspan-rtp-spsc-test)

# Synthetic independent capture transport; no audio devices opened.
add_executable(mixspan-capture-transport-test ../Engine/test_capture_transport.cpp)
add_test(NAME MixSpanCaptureTransport COMMAND mixspan-capture-transport-test)

add_executable(mixspan-capture-concurrent-test ../Engine/test_capture_transport_concurrent.cpp)
target_link_libraries(mixspan-capture-concurrent-test PRIVATE Threads::Threads)
add_test(NAME MixSpanCaptureConcurrent COMMAND mixspan-capture-concurrent-test)
set_tests_properties(MixSpanCaptureConcurrent PROPERTIES TIMEOUT 30)

# Synthetic matrix-to-capture integration, without opening audio devices.
add_executable(mixspan-matrix-capture-test ../Engine/test_matrix_capture_bridge.cpp)
add_test(NAME MixSpanMatrixCaptureBridge COMMAND mixspan-matrix-capture-test)
# Synthetic PCM only: no audio devices or monitoring.
add_executable(mixspan-matrix-concurrent-test ../Engine/test_matrix_concurrent.cpp)
target_link_libraries(mixspan-matrix-concurrent-test PRIVATE Threads::Threads)
add_test(NAME MixSpanMatrixConcurrentCommands COMMAND mixspan-matrix-concurrent-test)
set_tests_properties(MixSpanMatrixConcurrentCommands PROPERTIES TIMEOUT 30)

add_executable(mixspan-matrix-deferral-test ../Engine/test_matrix_deferral.cpp)
add_test(NAME MixSpanMatrixCommandDeferral COMMAND mixspan-matrix-deferral-test)

# Keep synthetic test assertions active even in Release builds.
# Production host and miniaudio flags are intentionally unchanged.
add_executable(mixspan-matrix-test ../Engine/test_matrix.cpp)
add_test(NAME MixSpanMatrix COMMAND mixspan-matrix-test)

foreach(test_target IN ITEMS
    mixspan-rtp-test mixspan-rtp-spsc-test
    mixspan-capture-transport-test mixspan-capture-concurrent-test
    mixspan-matrix-capture-test mixspan-matrix-concurrent-test
    mixspan-matrix-deferral-test mixspan-matrix-test)
  if(MSVC)
    target_compile_options(${test_target} PRIVATE /UNDEBUG)
  else()
    target_compile_options(${test_target} PRIVATE -UNDEBUG)
  endif()
endforeach()

add_executable(mixspan-live-peer-reset-test ../Engine/test_live_peer_reset.cpp)
target_link_libraries(mixspan-live-peer-reset-test PRIVATE Threads::Threads)
add_test(NAME MixSpanLivePeerReset COMMAND mixspan-live-peer-reset-test)
set_tests_properties(MixSpanLivePeerReset PROPERTIES TIMEOUT 30)
