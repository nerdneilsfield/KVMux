cmake_minimum_required(VERSION 3.25)

if(APPLE)
    project(KVMux VERSION 1.0.4 LANGUAGES C CXX OBJCXX)
else()
project(KVMux VERSION 1.0.4 LANGUAGES C CXX)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Prefer distribution binutils over a foreign/user-installed linker. The
    # system linker knows the host's multiarch library layout; Linuxbrew's
    # linker may otherwise be selected by the compiler driver through PATH.
    if(EXISTS "/usr/bin/ld.bfd")
        add_link_options("-B/usr/bin" "-fuse-ld=bfd")
    endif()
endif()

include(CTest)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CodecBackends)
include(Ch341Usb)
find_package(FFmpeg REQUIRED)
option(KVMUX_BUILD_GUI "Build the desktop GUI and its display dependencies" ON)
# GL entry points come from glad through SDL_GL_GetProcAddress, and SDL loads
# OpenGL.framework at run time on macOS. The macOS 27 SDK no longer ships
# OpenGL.framework, so CMake's OpenGL::GL target points at a missing path.
if(KVMUX_BUILD_GUI AND NOT APPLE)
    find_package(OpenGL REQUIRED)
    set(KVMUX_OPENGL_LIBRARY OpenGL::GL)
endif()
add_subdirectory(third_party)

option(KVMUX_ENABLE_SANITIZERS "Enable the supported address and undefined behavior sanitizers" OFF)

add_library(kvmux_core STATIC
    src/control/ch341_usb.cpp
    src/control/ch9329_protocol.cpp
    src/control/control_queue.cpp
    src/control/hid_keyboard.cpp
    src/control/serial_transport.cpp
    src/control/serial_worker.cpp
    src/input/input_router.cpp
    src/input/us_ascii_text.cpp
    src/input/windows_hex_text.cpp
    src/network/relay_selection.cpp
    src/network/relay_server.cpp
    src/network/relay_client.cpp
    src/network/media_codec_wire.cpp
    src/network/relay_wire.cpp
    src/network/relay_session.cpp
    src/network/udp_socket.cpp
    src/network/udp_media.cpp
    src/network/kcp_channel.cpp
    src/support/build_info.cpp
    src/support/crc32.cpp
    src/support/config.cpp
    src/support/diagnostics.cpp
    src/video/codec/codec_benchmark.cpp
    src/video/codec/codec_factory.cpp
    src/video/codec/ffmpeg_decoder.cpp
    src/video/codec/ffmpeg_encoder.cpp
    src/video/capture_sample.cpp
    src/video/video_processor.cpp
    src/video/video_pipeline.cpp
)
add_library(kvmux::core ALIAS kvmux_core)
target_compile_definitions(kvmux_core PRIVATE
    KVMUX_LINUX_ARM64=$<AND:$<PLATFORM_ID:Linux>,$<OR:$<STREQUAL:${CMAKE_SYSTEM_PROCESSOR},aarch64>,$<STREQUAL:${CMAKE_SYSTEM_PROCESSOR},arm64>>>
    KVMUX_WINDOWS_CODECS=$<PLATFORM_ID:Windows>
    KVMUX_LINUX_CODECS=$<PLATFORM_ID:Linux>
    KVMUX_HAS_JETSON_ENCODER=${KVMUX_HAS_JETSON_ENCODER}
    KVMUX_HAS_VIDEOTOOLBOX=${KVMUX_HAS_VIDEOTOOLBOX})
if(KVMUX_HAS_JETSON_ENCODER)
    target_sources(kvmux_core PRIVATE src/video/codec/jetson_encoder.cpp)
    target_link_libraries(kvmux_core PRIVATE PkgConfig::KVMUX_GSTREAMER)
endif()
if(KVMUX_HAS_VIDEOTOOLBOX)
    target_link_libraries(kvmux_core PRIVATE
        "${KVMUX_VIDEOTOOLBOX_FRAMEWORK}" "${KVMUX_COREFOUNDATION_FRAMEWORK}")
endif()

add_library(kvmux_capture STATIC)
add_library(kvmux::capture ALIAS kvmux_capture)
target_compile_features(kvmux_capture PUBLIC cxx_std_20)
target_include_directories(kvmux_capture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(kvmux_capture PUBLIC kvmux::core)
if(WIN32)
    target_sources(kvmux_capture PRIVATE src/video/capture/capture_media_foundation.cpp)
    target_link_libraries(kvmux_capture PRIVATE mf mfplat mfreadwrite mfuuid ole32)
elseif(APPLE)
    target_sources(kvmux_capture PRIVATE src/video/capture/capture_avfoundation.mm)
    target_compile_options(kvmux_capture PRIVATE -fobjc-arc)
    target_link_libraries(kvmux_capture PRIVATE
        "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework Foundation")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(kvmux_capture PRIVATE src/video/capture/capture_v4l2.cpp)
else()
    message(FATAL_ERROR "KVMux capture supports Windows, Linux and macOS")
endif()

if(KVMUX_BUILD_GUI)
    add_library(kvmux_renderer STATIC src/render/video_renderer.cpp)
    add_library(kvmux::renderer ALIAS kvmux_renderer)
    target_compile_features(kvmux_renderer PUBLIC cxx_std_20)
    target_include_directories(kvmux_renderer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(kvmux_renderer PUBLIC kvmux::core kvmux::glad ${KVMUX_OPENGL_LIBRARY})
endif()
target_compile_features(kvmux_core PUBLIC cxx_std_20)
target_include_directories(kvmux_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(kvmux_core PUBLIC FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil FFmpeg::swscale kvmux::libserialport nlohmann_json::nlohmann_json spdlog::spdlog_header_only)
if(KVMUX_HAS_CH341_USB)
    target_sources(kvmux_core PRIVATE src/control/ch341_usb_transport.cpp)
    target_compile_definitions(kvmux_core PRIVATE KVMUX_HAS_CH341_USB=1)
    if(WIN32)
        target_link_libraries(kvmux_core PUBLIC kvmux_libusb)
    else()
        target_link_libraries(kvmux_core PUBLIC PkgConfig::KVMUX_LIBUSB)
    endif()
else()
    target_compile_definitions(kvmux_core PRIVATE KVMUX_HAS_CH341_USB=0)
endif()

target_link_libraries(kvmux_core PRIVATE kvmux::kcp)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Ubuntu's FFmpeg/GStreamer shared objects keep their dependencies in the
    # same multiarch directory.  Some non-system binutils do not search that
    # directory for DT_NEEDED libraries during final executable linking.
    set(kvmux_system_library_dirs)
    foreach(ffmpeg_library IN ITEMS
            FFmpeg_AVCODEC_LIBRARY FFmpeg_AVFORMAT_LIBRARY
            FFmpeg_AVUTIL_LIBRARY FFmpeg_SWSCALE_LIBRARY)
        get_filename_component(ffmpeg_library_dir
            "${${ffmpeg_library}}" DIRECTORY)
        if(ffmpeg_library_dir)
            list(APPEND kvmux_system_library_dirs "${ffmpeg_library_dir}")
        endif()
    endforeach()
    if(KVMUX_GSTREAMER_LIBRARY_DIRS)
        list(APPEND kvmux_system_library_dirs ${KVMUX_GSTREAMER_LIBRARY_DIRS})
    endif()
    list(REMOVE_DUPLICATES kvmux_system_library_dirs)
    foreach(system_library_dir IN LISTS kvmux_system_library_dirs)
        target_link_options(kvmux_core PUBLIC
            "-Wl,-rpath-link,${system_library_dir}")
    endforeach()
endif()

if(WIN32)
    target_link_libraries(kvmux_core PRIVATE ws2_32 winmm)
    target_compile_definitions(kvmux_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(MSVC)
    target_compile_options(kvmux_core PUBLIC /utf-8)
    target_compile_options(kvmux_core PRIVATE /W4 /permissive-)
    target_compile_options(kvmux_capture PRIVATE /W4 /permissive-)
    if(KVMUX_BUILD_GUI)
        target_compile_options(kvmux_renderer PRIVATE /W4 /permissive-)
    endif()
else()
    target_compile_options(kvmux_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    target_compile_options(kvmux_capture PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    if(KVMUX_BUILD_GUI)
        target_compile_options(kvmux_renderer PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    endif()
endif()

if(KVMUX_ENABLE_SANITIZERS)
    if(MSVC)
        message(FATAL_ERROR "KVMUX_ENABLE_SANITIZERS is not supported by the MSVC preset")
    endif()
    target_compile_options(kvmux_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(kvmux_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

add_executable(kvmux-benchmark EXCLUDE_FROM_ALL tests/codec_benchmark.cpp)
target_link_libraries(kvmux-benchmark PRIVATE kvmux::core)

add_executable(kvmux-relay src/app/relay_main.cpp src/app/probe.cpp)
target_link_libraries(kvmux-relay PRIVATE kvmux::capture)

if(KVMUX_BUILD_GUI)
    add_executable(kvmux src/app/main.cpp src/app/kvm_session.cpp src/app/recording.cpp
        src/app/scroll_stitcher.cpp src/app/ui_panels.cpp src/app/event_router.cpp)
    # SDL_GetBasePath resolves to Contents/Resources in a macOS bundle.
    set(kvmux_branding "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding")
    if(APPLE)
        target_sources(kvmux PRIVATE "${kvmux_branding}/app.icns"
            "${kvmux_branding}/logo.png" "${kvmux_branding}/app-icon.png")
        set_source_files_properties("${kvmux_branding}/app.icns" PROPERTIES
            MACOSX_PACKAGE_LOCATION Resources)
        set_source_files_properties("${kvmux_branding}/logo.png" "${kvmux_branding}/app-icon.png" PROPERTIES
            MACOSX_PACKAGE_LOCATION Resources/assets/branding)
    else()
        add_custom_command(TARGET kvmux POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:kvmux>/assets/branding"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${kvmux_branding}/logo.png" "${kvmux_branding}/app-icon.png"
                "$<TARGET_FILE_DIR:kvmux>/assets/branding")
    endif()
    if(WIN32)
        enable_language(RC)
        configure_file(packaging/windows/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)
        target_sources(kvmux PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
    endif()
    if(APPLE)
        configure_file(packaging/macos/Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
        set_target_properties(kvmux PROPERTIES MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
    endif()
    target_link_libraries(kvmux PRIVATE kvmux::core kvmux::capture kvmux::renderer kvmux::imgui kvmux::glad SDL3::SDL3 ${KVMUX_OPENGL_LIBRARY})
    set(kvmux_inter_cpp "${CMAKE_CURRENT_BINARY_DIR}/inter_regular.cpp")
    add_custom_command(
        OUTPUT "${kvmux_inter_cpp}"
        COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/Inter-Regular.ttf"
            "${kvmux_inter_cpp}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_font.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/Inter-Regular.ttf"
        VERBATIM)
    target_sources(kvmux PRIVATE "${kvmux_inter_cpp}")
endif()

if(BUILD_TESTING)
    # Inject only backend factories to exercise deferred hardware startup failure.
    add_executable(kvmux_codec_startup_fallback_test
        tests/codec_startup_fallback_test.cpp src/video/codec/codec_factory.cpp)
    target_compile_features(kvmux_codec_startup_fallback_test PRIVATE cxx_std_20)
    target_include_directories(kvmux_codec_startup_fallback_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(kvmux_codec_startup_fallback_test PRIVATE FFmpeg::avutil)
    target_compile_definitions(kvmux_codec_startup_fallback_test PRIVATE
        KVMUX_HAS_JETSON_ENCODER=0 KVMUX_HAS_VIDEOTOOLBOX=1)
    add_test(NAME codec_startup_fallback COMMAND kvmux_codec_startup_fallback_test)

    add_executable(kvmux_codec_factory_test tests/codec_factory_test.cpp)
    target_link_libraries(kvmux_codec_factory_test PRIVATE kvmux::core)
    target_compile_definitions(kvmux_codec_factory_test PRIVATE
        KVMUX_HAS_JETSON_ENCODER=${KVMUX_HAS_JETSON_ENCODER}
        KVMUX_HAS_VIDEOTOOLBOX=${KVMUX_HAS_VIDEOTOOLBOX})
    add_test(NAME codec_factory COMMAND kvmux_codec_factory_test)

    add_executable(kvmux_ffmpeg_encoder_test tests/ffmpeg_encoder_test.cpp)
    target_link_libraries(kvmux_ffmpeg_encoder_test PRIVATE kvmux::core)
    add_test(NAME ffmpeg_encoder COMMAND kvmux_ffmpeg_encoder_test)
    set_tests_properties(ffmpeg_encoder PROPERTIES SKIP_RETURN_CODE 77)

    if(KVMUX_BUILD_GUI)
    add_executable(kvmux_scroll_stitcher_test tests/scroll_stitcher_test.cpp src/app/scroll_stitcher.cpp)
    target_compile_features(kvmux_scroll_stitcher_test PRIVATE cxx_std_20)
    target_include_directories(kvmux_scroll_stitcher_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME scroll_stitcher COMMAND kvmux_scroll_stitcher_test)

    add_executable(kvmux_recording_test tests/recording_test.cpp src/app/recording.cpp src/app/scroll_stitcher.cpp)
    target_compile_features(kvmux_recording_test PRIVATE cxx_std_20)
    target_include_directories(kvmux_recording_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(kvmux_recording_test PRIVATE FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil FFmpeg::swscale SDL3::SDL3 spdlog::spdlog_header_only)
    add_test(NAME recording COMMAND kvmux_recording_test)

    endif()

    add_executable(kvmux_ffmpeg_decoder_test tests/ffmpeg_decoder_test.cpp)
    target_link_libraries(kvmux_ffmpeg_decoder_test PRIVATE kvmux::core)
    add_test(NAME ffmpeg_decoder COMMAND kvmux_ffmpeg_decoder_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/hevc_1080p60.h265")

    if(KVMUX_HAS_JETSON_ENCODER)
        # Manual hardware qualification only; not part of ordinary CTest runs.
        add_executable(kvmux_jetson_encoder_test tests/jetson_encoder_test.cpp)
        target_link_libraries(kvmux_jetson_encoder_test PRIVATE kvmux::core)
    endif()

    if(APPLE AND KVMUX_BUILD_GUI)
        add_executable(kvmux_video_renderer_test tests/video_renderer_macos_test.cpp src/app/kvm_session.cpp)
        target_link_libraries(kvmux_video_renderer_test PRIVATE kvmux::renderer kvmux::imgui kvmux::capture)
        add_test(NAME video_renderer COMMAND kvmux_video_renderer_test
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg")
        set_tests_properties(video_renderer PROPERTIES TIMEOUT 30)
    endif()

    add_executable(kvmux_kvm_session_input_test tests/kvm_session_input_test.cpp src/app/kvm_session.cpp)
    target_link_libraries(kvmux_kvm_session_input_test PRIVATE kvmux::core kvmux::capture)
    add_test(NAME kvm_session_input COMMAND kvmux_kvm_session_input_test)
    set_tests_properties(kvm_session_input PROPERTIES TIMEOUT 30)

    add_executable(kvmux_paste_cancel_test tests/paste_cancel_test.cpp src/app/kvm_session.cpp)
    target_link_libraries(kvmux_paste_cancel_test PRIVATE kvmux::core kvmux::capture)
    add_test(NAME paste_cancel COMMAND kvmux_paste_cancel_test)
    set_tests_properties(paste_cancel PROPERTIES TIMEOUT 120)

    add_executable(kvmux_relay_selection_test tests/relay_selection_test.cpp)
    target_link_libraries(kvmux_relay_selection_test PRIVATE kvmux::core)
    add_test(NAME relay_selection COMMAND kvmux_relay_selection_test)

    add_executable(kvmux_build_info_test tests/build_info_test.cpp)
    target_link_libraries(kvmux_build_info_test PRIVATE kvmux::core)
    add_test(NAME build_info COMMAND kvmux_build_info_test)

    add_executable(kvmux_capture_mode_query_test
                   tests/capture_mode_query_test.cpp)
    target_link_libraries(kvmux_capture_mode_query_test PRIVATE kvmux::core)
    add_test(NAME capture_mode_query COMMAND kvmux_capture_mode_query_test)

    add_executable(kvmux_ch9329_control_test tests/ch9329_control_test.cpp)
    target_link_libraries(kvmux_ch9329_control_test PRIVATE kvmux::core)
    add_test(NAME ch9329_control COMMAND kvmux_ch9329_control_test)

    add_executable(kvmux_serial_worker_test tests/serial_worker_test.cpp)
    target_link_libraries(kvmux_serial_worker_test PRIVATE kvmux::core)
    add_test(NAME serial_worker COMMAND kvmux_serial_worker_test)

    add_executable(kvmux_ch341_direct_test tests/ch341_direct_test.cpp)
    target_link_libraries(kvmux_ch341_direct_test PRIVATE kvmux::core)
    add_test(NAME ch341_direct COMMAND kvmux_ch341_direct_test)

    add_executable(kvmux_config_test tests/config_test.cpp)
    target_link_libraries(kvmux_config_test PRIVATE kvmux::core)
    add_test(NAME config COMMAND kvmux_config_test)

    add_executable(kvmux_us_ascii_text_test tests/us_ascii_text_test.cpp)
    target_link_libraries(kvmux_us_ascii_text_test PRIVATE kvmux::core)
    add_test(NAME us_ascii_text COMMAND kvmux_us_ascii_text_test)
    add_executable(kvmux_windows_hex_text_test tests/windows_hex_text_test.cpp)
    target_link_libraries(kvmux_windows_hex_text_test PRIVATE kvmux::core)
    add_test(NAME windows_hex_text COMMAND kvmux_windows_hex_text_test)

    add_executable(kvmux_input_router_test tests/input_router_test.cpp)
    target_link_libraries(kvmux_input_router_test PRIVATE kvmux::core)
    add_test(NAME input_router COMMAND kvmux_input_router_test)

    add_executable(kvmux_relay_wire_test tests/relay_wire_test.cpp)
    target_link_libraries(kvmux_relay_wire_test PRIVATE kvmux::core)
    add_test(NAME relay_wire COMMAND kvmux_relay_wire_test)

    add_executable(kvmux_relay_client_status_test tests/relay_client_status_test.cpp)
    target_link_libraries(kvmux_relay_client_status_test PRIVATE kvmux::core)
    add_test(NAME relay_client_status COMMAND kvmux_relay_client_status_test)

    add_executable(kvmux_relay_session_test tests/relay_session_test.cpp)
    target_link_libraries(kvmux_relay_session_test PRIVATE kvmux::core)
    add_test(NAME relay_session COMMAND kvmux_relay_session_test)

    # These two drive kvmux-relay with fork/execv/waitpid, so they are POSIX-only.
    if(NOT WIN32)
        add_executable(kvmux_relay_role_test tests/relay_role_test.cpp)
        target_link_libraries(kvmux_relay_role_test PRIVATE kvmux::core)
        add_test(NAME relay_role COMMAND kvmux_relay_role_test
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg"
            "$<TARGET_FILE:kvmux-relay>")
        set_tests_properties(relay_role PROPERTIES TIMEOUT 60)

        add_executable(kvmux_probe_cli_test tests/probe_cli_test.cpp)
        target_link_libraries(kvmux_probe_cli_test PRIVATE kvmux::core)
        add_test(NAME probe_cli COMMAND kvmux_probe_cli_test
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg"
            "$<TARGET_FILE:kvmux-relay>")
        set_tests_properties(probe_cli PROPERTIES TIMEOUT 90)
    endif()

    add_executable(kvmux_relay_client_role_test
        tests/relay_client_role_test.cpp src/app/kvm_session.cpp)
    target_link_libraries(kvmux_relay_client_role_test PRIVATE kvmux::core)
    add_test(NAME relay_client_role COMMAND kvmux_relay_client_role_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg")
    set_tests_properties(relay_client_role PROPERTIES TIMEOUT 60)

    add_executable(kvmux_udp_media_test tests/udp_media_test.cpp)
    target_link_libraries(kvmux_udp_media_test PRIVATE kvmux::core)
    add_test(NAME udp_media COMMAND kvmux_udp_media_test)
    set_tests_properties(udp_media PROPERTIES TIMEOUT 30)

    add_executable(kvmux_udp_kcp_test tests/udp_kcp_test.cpp)
    target_link_libraries(kvmux_udp_kcp_test PRIVATE kvmux::core)
    add_test(NAME udp_kcp COMMAND kvmux_udp_kcp_test)
    set_tests_properties(udp_kcp PROPERTIES TIMEOUT 15)


    add_executable(kvmux_relay_server_test tests/relay_server_test.cpp src/app/kvm_session.cpp)
    target_link_libraries(kvmux_relay_server_test PRIVATE kvmux::core)
    add_test(NAME relay_server COMMAND kvmux_relay_server_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg")
    set_tests_properties(relay_server PROPERTIES TIMEOUT 15)

    add_executable(kvmux_relay_recovery_test tests/relay_recovery_test.cpp src/app/kvm_session.cpp)
    target_link_libraries(kvmux_relay_recovery_test PRIVATE kvmux::core)
    add_test(NAME relay_recovery COMMAND kvmux_relay_recovery_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg")
    set_tests_properties(relay_recovery PROPERTIES TIMEOUT 35)

    add_executable(kvmux_media_codec_wire_test tests/media_codec_wire_test.cpp)
    target_link_libraries(kvmux_media_codec_wire_test PRIVATE kvmux::core)
    add_test(NAME media_codec_wire COMMAND kvmux_media_codec_wire_test)


    add_executable(kvmux_relay_client_test tests/relay_client_test.cpp src/app/kvm_session.cpp)
    target_link_libraries(kvmux_relay_client_test PRIVATE kvmux::core)
    add_test(NAME relay_client COMMAND kvmux_relay_client_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/hevc_1080p60.h265")
    set_tests_properties(relay_client PROPERTIES TIMEOUT 30)

    add_executable(kvmux_video_contract_test tests/video_contract_test.cpp)
    target_link_libraries(kvmux_video_contract_test PRIVATE kvmux::core)
    add_test(NAME video_contract COMMAND kvmux_video_contract_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg")

    add_executable(kvmux_frame_upload_test tests/frame_upload_test.cpp)
    target_link_libraries(kvmux_frame_upload_test PRIVATE kvmux::core)
    add_test(NAME frame_upload COMMAND kvmux_frame_upload_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/red16.jpg")
    set_tests_properties(frame_upload PROPERTIES TIMEOUT 30)

    if(KVMUX_BUILD_GUI)
        add_executable(kvmux_ui_theme_contrast_test
            tests/ui_theme_contrast_test.cpp)
        target_link_libraries(kvmux_ui_theme_contrast_test PRIVATE kvmux::core
            kvmux::imgui)
        add_test(NAME ui_theme_contrast COMMAND kvmux_ui_theme_contrast_test)
    endif()
endif()

include(GNUInstallDirs)
if(WIN32)
    # FFmpeg's shared SDK keeps its DLLs (including codec dependencies) in bin.
    get_filename_component(kvmux_ffmpeg_prefix "${FFmpeg_INCLUDE_DIR}" DIRECTORY)
    file(GLOB kvmux_ffmpeg_dlls "${kvmux_ffmpeg_prefix}/bin/*.dll")
    if(NOT kvmux_ffmpeg_dlls)
        message(FATAL_ERROR "Windows requires an FFmpeg shared SDK with DLLs beside include/ in bin/")
    endif()
    set(kvmux_runtime_dlls ${kvmux_ffmpeg_dlls} "$<TARGET_FILE:kvmux_libserialport>")
    if(KVMUX_BUILD_GUI)
        list(APPEND kvmux_runtime_dlls "$<TARGET_FILE:SDL3::SDL3>")
    endif()
    if(KVMUX_LIBUSB_DLL)
        list(APPEND kvmux_runtime_dlls "${KVMUX_LIBUSB_DLL}")
    endif()
    if(KVMUX_LIBUSB_LICENSE)
        list(APPEND kvmux_runtime_dlls "${KVMUX_LIBUSB_LICENSE}")
    endif()
    # All executables, including CTest binaries, share this output directory.
    add_custom_target(kvmux_runtime ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${kvmux_runtime_dlls} "$<TARGET_FILE_DIR:kvmux-relay>"
        COMMAND_EXPAND_LISTS VERBATIM)
    add_dependencies(kvmux-relay kvmux_runtime)
    add_dependencies(kvmux-benchmark kvmux_runtime)
    if(KVMUX_BUILD_GUI)
        add_dependencies(kvmux kvmux_runtime)
    endif()
    if(BUILD_TESTING)
        get_property(kvmux_build_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
        foreach(target IN LISTS kvmux_build_targets)
            if(target MATCHES "^kvmux_.*_test$")
                add_dependencies(${target} kvmux_runtime)
            endif()
        endforeach()
    endif()
    install(FILES ${kvmux_runtime_dlls} DESTINATION "${CMAKE_INSTALL_BINDIR}")
    file(GLOB kvmux_ffmpeg_notices
        "${kvmux_ffmpeg_prefix}/LICENSE*" "${kvmux_ffmpeg_prefix}/README*")
    if(kvmux_ffmpeg_notices)
        install(FILES ${kvmux_ffmpeg_notices}
            DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/kvmux/licenses/ffmpeg")
    endif()
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        # Debug installs are for local/CI smoke checks, not redistribution.
        set(CMAKE_INSTALL_DEBUG_LIBRARIES TRUE)
        set(CMAKE_INSTALL_UCRT_LIBRARIES TRUE)
    endif()
    include(InstallRequiredSystemLibraries)
endif()
install(TARGETS kvmux-relay RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
if(KVMUX_BUILD_GUI)
    if(APPLE)
        set_target_properties(kvmux PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks")
        install(TARGETS kvmux RUNTIME_DEPENDENCY_SET kvmux_runtime BUNDLE DESTINATION .)
        install(RUNTIME_DEPENDENCY_SET kvmux_runtime
            DESTINATION "kvmux.app/Contents/Frameworks"
            PRE_EXCLUDE_REGEXES "/System/Library/.*" "/usr/lib/.*")
        install(FILES $<TARGET_FILE:SDL3::SDL3> DESTINATION "kvmux.app/Contents/Frameworks")
        install(CODE [[
            include(BundleUtilities)
            fixup_bundle("${CMAKE_INSTALL_PREFIX}/kvmux.app/Contents/MacOS/kvmux" "" "${CMAKE_INSTALL_PREFIX}/kvmux.app/Contents/Frameworks")
            execute_process(
                COMMAND codesign --force --deep --sign - "${CMAKE_INSTALL_PREFIX}/kvmux.app"
                COMMAND_ERROR_IS_FATAL ANY
            )
        ]])
    else()
        install(TARGETS kvmux RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
        install(FILES "${kvmux_branding}/logo.png" "${kvmux_branding}/app-icon.png"
            DESTINATION "${CMAKE_INSTALL_BINDIR}/assets/branding")
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set_target_properties(kvmux PROPERTIES
                INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
            install(TARGETS SDL3-shared LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
            install(FILES "${kvmux_branding}/app-icon.png"
                DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/1024x1024/apps" RENAME kvmux.png)
            install(FILES packaging/linux/dev.kvmux.desktop
                DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")
        endif()
    endif()
endif()
install(FILES third_party/INVENTORY.md DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/kvmux")
foreach(dependency IN ITEMS SDL imgui libserialport glad nlohmann_json spdlog fonts)
    file(GLOB dependency_notices
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${dependency}/LICENSE*"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${dependency}/COPYING*")
    install(FILES ${dependency_notices}
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/kvmux/licenses/${dependency}")
endforeach()

# Linux .deb for the release workflow: `cpack -G DEB` in a Linux build tree.
# dpkg-shlibdeps derives the FFmpeg/libusb package dependencies of the Ubuntu
# release that built it. The package installs under /opt/kvmux because it
# carries its own libSDL3.so.0, which must not collide with a system SDL3.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CPACK_GENERATOR "DEB")
    set(CPACK_PACKAGE_NAME "kvmux")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Low-latency KVM viewer for USB capture and CH9329 control")
    set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/nerdneilsfield/KVMux")
    set(CPACK_PACKAGING_INSTALL_PREFIX "/opt/kvmux")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "KVMux <https://github.com/nerdneilsfield/KVMux>")
    set(CPACK_DEBIAN_PACKAGE_SECTION "video")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    # The bundled SDL3 is private to the package, not a dependency to resolve.
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS "${CMAKE_BINARY_DIR}/third_party/SDL")
    include(CPack)
endif()
