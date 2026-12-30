cmake_minimum_required(VERSION 3.20)
project(virtual-wii-u-gamepad VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

if(ANDROID)
    # Official Google NDK Prefab OpenSSL (provided by Gradle: com.android.ndk.thirdparty:openssl)
    find_package(openssl REQUIRED CONFIG)

    # Fetch and build minimal static libusb-1.0 for Android USB Host (libusb_wrap_sys_device)
    include(FetchContent)
    FetchContent_Declare(
        libusb
        URL https://github.com/libusb/libusb/releases/download/v1.0.27/libusb-1.0.27.tar.bz2
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(libusb)

    add_library(usb_1_0 STATIC
        ${libusb_SOURCE_DIR}/libusb/core.c
        ${libusb_SOURCE_DIR}/libusb/descriptor.c
        ${libusb_SOURCE_DIR}/libusb/hotplug.c
        ${libusb_SOURCE_DIR}/libusb/io.c
        ${libusb_SOURCE_DIR}/libusb/strerror.c
        ${libusb_SOURCE_DIR}/libusb/sync.c
        ${libusb_SOURCE_DIR}/libusb/os/events_posix.c
        ${libusb_SOURCE_DIR}/libusb/os/threads_posix.c
        ${libusb_SOURCE_DIR}/libusb/os/linux_usbfs.c
        ${libusb_SOURCE_DIR}/libusb/os/linux_netlink.c
    )
    target_include_directories(usb_1_0
        PUBLIC ${libusb_SOURCE_DIR}/libusb
        PRIVATE ${libusb_SOURCE_DIR}/android ${libusb_SOURCE_DIR}/libusb/os
    )
    target_compile_definitions(usb_1_0 PRIVATE __ANDROID__=1)
    target_compile_options(usb_1_0 PRIVATE -O2 -fvisibility=hidden -w)
    target_link_libraries(usb_1_0 PUBLIC log)
else()
    find_package(OpenSSL REQUIRED)
    find_package(PkgConfig REQUIRED)
    find_package(CURL REQUIRED)
    find_package(Qt6 REQUIRED COMPONENTS Widgets)
    pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
    pkg_check_modules(AVCODEC REQUIRED IMPORTED_TARGET libavcodec libavutil)
    pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
endif()

find_path(XBYAK_INCLUDE_DIR xbyak/xbyak.h)
if(NOT XBYAK_INCLUDE_DIR)
    set(XBYAK_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/third_party/xbyak)
endif()

if(NOT ANDROID)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        add_compile_options(-march=x86-64-v2)
    endif()
endif()

set(VWUG_WARNINGS -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-invalid-offsetof)
if(WIN32)
    add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _FILE_OFFSET_BITS=64)
endif()

# ---- Core GamePad hardware model + ARM926 CPU/JIT + 5 GHz USB Wi-Fi STA + H.264 decoder
add_library(vwug_core STATIC
    src/cpu/arm926/arm926.cpp
    src/cpu/arm926/arm926_thumb.cpp
    src/cpu/arm926/arm926_cp15.cpp
    src/soc/interrupt_controller.cpp
    src/soc/timer.cpp
    src/soc/dma.cpp
    src/soc/spi.cpp
    src/soc/sd_host.cpp
    src/soc/sound_in.cpp
    src/chips/serial_flash.cpp
    src/debug/switches.cpp
    src/air/air.cpp
    src/air/world_clock.cpp
    src/gamepad/camera_encoder.cpp
    src/gamepad/flash.cpp
    src/gamepad/gamepad.cpp
    src/gamepad/i2c.cpp
    src/gamepad/lcd.cpp
    src/gamepad/nfc.cpp
    src/gamepad/soc.cpp
    src/gamepad/sound.cpp
    src/gamepad/station.cpp
    src/gamepad/uart.cpp
    src/gamepad/uic.cpp
    src/gamepad/video_decoder.cpp
    src/gamepad/wifi.cpp
    src/provision/tvcode_builder.cpp
    src/host/posix.cpp
    src/host/net.cpp
    src/host/audio_jack.cpp
    src/host/video/h264_encoder.cpp
    src/host/radio/radio_device.cpp
    src/host/radio/rtw8822b_tables.cpp
    src/host/radio/rtw8822bu.cpp
    src/host/radio/wifi_crypto.cpp
    src/host/radio/softsta.cpp
    src/host/radio/usb_sta_bridge.cpp
    src/host/radio/usb_transport.cpp
)

if(ANDROID)
    # Prefer minimal static FFmpeg H.264 decoder (tools/build_ffmpeg_h264_android.sh) for true 0-frame
    # synchronous decode (~0.3 ms on ARM64 NEON); fall back to Android NDK AMediaCodec otherwise.
    set(VWUG_FFMPEG_H264_DIR "${CMAKE_SOURCE_DIR}/build/ffmpeg-h264-android-arm64" CACHE PATH "Minimal FFmpeg H.264 decoder for Android arm64-v8a")
    if(EXISTS "${VWUG_FFMPEG_H264_DIR}/lib/libavcodec.a" AND EXISTS "${VWUG_FFMPEG_H264_DIR}/lib/libavutil.a")
        message(STATUS "Android H.264 decoder: zero-latency FFmpeg libavcodec at ${VWUG_FFMPEG_H264_DIR}")
        target_sources(vwug_core PRIVATE src/host/video/ffmpeg_h264.cpp)
        target_include_directories(vwug_core PRIVATE "${VWUG_FFMPEG_H264_DIR}/include")
        target_link_libraries(vwug_core PUBLIC
            "${VWUG_FFMPEG_H264_DIR}/lib/libavcodec.a"
            "${VWUG_FFMPEG_H264_DIR}/lib/libavutil.a")
    else()
        message(STATUS "Android H.264 decoder: AMediaCodec fallback (run tools/build_ffmpeg_h264_android.sh for 0-frame FFmpeg decode)")
        target_sources(vwug_core PRIVATE src/host/video/mediacodec_h264.cpp)
    endif()
else()
    target_sources(vwug_core PRIVATE
        src/host/video/ffmpeg_h264.cpp
        src/host/nfc/usb_nfc.cpp
        src/host/nfc/pcsc_nfc.cpp
        src/host/nfc/pasori_nfc.cpp
        src/host/ir/usb_ir.cpp
        src/host/ir/irdroid_ir.cpp
        src/host/ir/stir4200_ir.cpp
    )
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
    target_sources(vwug_core PRIVATE src/cpu/aarch64/arm926/jit.cpp)
else()
    target_sources(vwug_core PRIVATE src/cpu/arm926/jit.cpp)
    target_include_directories(vwug_core SYSTEM PRIVATE ${XBYAK_INCLUDE_DIR})
endif()

# Optional patched x264 for GamePad front camera H.264 encoding (tools/build_x264_drh.sh / tools/build_x264_drh_android.sh)
if(ANDROID)
    set(VWUG_X264_DRH_DIR "${CMAKE_SOURCE_DIR}/build/x264-drh-android-arm64" CACHE PATH "Patched x264 for Android arm64-v8a")
else()
    set(VWUG_X264_DRH_DIR "${CMAKE_SOURCE_DIR}/build/x264-drh" CACHE PATH "Optional x264 built with third_party/x264-drh-mode.patch")
endif()
if(EXISTS "${VWUG_X264_DRH_DIR}/libx264.a")
    message(STATUS "GamePad camera encoder: patched x264 found at ${VWUG_X264_DRH_DIR}")
    set_source_files_properties(src/host/video/h264_encoder.cpp PROPERTIES
        COMPILE_DEFINITIONS VIRTUAL_WII_U_X264_DRH
        INCLUDE_DIRECTORIES "${VWUG_X264_DRH_DIR}")
    target_link_libraries(vwug_core PUBLIC "${VWUG_X264_DRH_DIR}/libx264.a")
else()
    message(STATUS "GamePad camera encoder: no patched x264 (run tools/build_x264_drh.sh to enable camera H.264 encoding)")
endif()

target_include_directories(vwug_core PUBLIC src)
if(ANDROID)
    target_link_libraries(vwug_core PUBLIC openssl::crypto usb_1_0 mediandk android log Threads::Threads)
else()
    target_include_directories(vwug_core PRIVATE ${AVCODEC_INCLUDE_DIRS})
    target_link_libraries(vwug_core PUBLIC OpenSSL::Crypto PkgConfig::AVCODEC PkgConfig::LIBUSB Threads::Threads)
    if(APPLE)
        target_link_libraries(vwug_core PUBLIC
            "-framework CoreAudio"
            "-framework PCSC"
            "-framework IOKit"
            "-framework CoreFoundation")
    endif()
    if(WIN32)
        target_link_libraries(vwug_core PUBLIC ws2_32 iphlpapi winscard dwmapi ole32 setupapi uuid)
    elseif(UNIX AND NOT APPLE)
        pkg_check_modules(PCSCLITE IMPORTED_TARGET libpcsclite)
        if(PCSCLITE_FOUND)
            target_link_libraries(vwug_core PUBLIC PkgConfig::PCSCLITE)
            target_compile_definitions(vwug_core PRIVATE VWUG_HAVE_PCSCLITE=1)
        endif()
    endif()
endif()
target_compile_options(vwug_core PRIVATE -O3 ${VWUG_WARNINGS})

# ---- GamePad-only NUS downloader & flash builder
add_library(vwug_provision STATIC
    src/provision/keys.cpp
    src/provision/nus.cpp
    src/provision/gamepad_builder.cpp
    src/provision/gamepad_provisioner.cpp
)
if(ANDROID)
    target_sources(vwug_provision PRIVATE src/provision/http_android.cpp)
    target_link_libraries(vwug_provision PUBLIC openssl::crypto)
else()
    target_sources(vwug_provision PRIVATE src/provision/http.cpp)
    target_link_libraries(vwug_provision PRIVATE CURL::libcurl PUBLIC OpenSSL::Crypto)
endif()
target_include_directories(vwug_provision PUBLIC src)
target_compile_options(vwug_provision PRIVATE -O3 ${VWUG_WARNINGS})

if(ANDROID)
    # ---- Android JNI shared library
    add_library(vwug_android SHARED
        android/app/src/main/cpp/vwug_jni.cpp
    )
    target_link_libraries(vwug_android PRIVATE vwug_core vwug_provision aaudio mediandk android log)
    target_compile_definitions(vwug_android PRIVATE VWUG_VERSION="${PROJECT_VERSION}")
    target_compile_options(vwug_android PRIVATE -O3 ${VWUG_WARNINGS})
else()
    # ---- Standalone Qt6 + SDL3 Desktop Application
    add_executable(virtual-wii-u-gamepad
        src/app/main.cpp
        src/app/prefs.cpp
        src/app/settings.cpp
        src/app/input.cpp
        src/app/controls.cpp
        src/app/audio.cpp
        src/app/camera.cpp
        src/app/gui/design.cpp
        src/app/gui/keys.cpp
        src/app/gui/screen_widget.cpp
        src/app/gui/setup_dialog.cpp
        src/app/gui/settings_dialogs.cpp
        src/app/gui/input_dialog.cpp
        src/app/gui/main_window.cpp
    )
    target_link_libraries(virtual-wii-u-gamepad PRIVATE vwug_core vwug_provision PkgConfig::SDL3 Qt6::Widgets)
    target_compile_definitions(virtual-wii-u-gamepad PRIVATE VWUG_VERSION="${PROJECT_VERSION}" QT_NO_KEYWORDS)
    target_compile_options(virtual-wii-u-gamepad PRIVATE -O3 ${VWUG_WARNINGS})
    if(WIN32)
        set_target_properties(virtual-wii-u-gamepad PROPERTIES WIN32_EXECUTABLE TRUE)
    endif()

    # Stage RTL8822BU firmware next to the executable
    add_custom_command(TARGET virtual-wii-u-gamepad POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_SOURCE_DIR}/resources/firmware/rtw8822b_fw.bin
                $<TARGET_FILE_DIR:virtual-wii-u-gamepad>/firmware/rtw8822b_fw.bin)

    # ---- Tests
    enable_testing()
    add_executable(softsta_check tests/softsta_check.cpp tests/support/softap.cpp)
    target_include_directories(softsta_check PRIVATE tests)
    target_link_libraries(softsta_check PRIVATE vwug_core)
    add_test(NAME softsta_check COMMAND softsta_check)

    add_executable(hardware_peripherals_check tests/hardware_peripherals_check.cpp)
    target_link_libraries(hardware_peripherals_check PRIVATE vwug_core)
    target_compile_options(hardware_peripherals_check PRIVATE ${VWUG_WARNINGS})
    add_test(NAME hardware_peripherals_check COMMAND hardware_peripherals_check)
endif()
