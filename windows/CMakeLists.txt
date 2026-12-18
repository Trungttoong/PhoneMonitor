cmake_minimum_required(VERSION 3.20)
project(PhoneMonitor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(FFMPEG_DIR "${CMAKE_SOURCE_DIR}/../third_party/ffmpeg" CACHE PATH "FFmpeg shared build dir")
set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/../third_party/imgui" CACHE PATH "Dear ImGui dir")
set(LIBUSB_DIR "${CMAKE_SOURCE_DIR}/../third_party/libusb" CACHE PATH "libusb dir")

add_executable(PhoneMonitor WIN32
    src/app.cpp
    src/engine.cpp
    src/settings.cpp
    src/capture.cpp
    src/encoder.cpp
    src/input.cpp
    src/net.cpp
    src/aoa.cpp
    src/adb.cpp
    src/vdisplay.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)

target_include_directories(PhoneMonitor PRIVATE "${FFMPEG_DIR}/include" "${IMGUI_DIR}" "${IMGUI_DIR}/backends" "${LIBUSB_DIR}/include")
target_link_directories(PhoneMonitor PRIVATE "${FFMPEG_DIR}/lib" "${LIBUSB_DIR}/VS2022/MS64/dll")
target_compile_definitions(PhoneMonitor PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(PhoneMonitor PRIVATE /W3 /utf-8 /O2)
endif()
target_link_libraries(PhoneMonitor PRIVATE
    avcodec avutil swscale libusb-1.0
    d3d11 d3dcompiler dxgi dwmapi ws2_32 setupapi cfgmgr32 user32 gdi32 shell32 ole32 winmm
)

file(GLOB FFMPEG_DLLS "${FFMPEG_DIR}/bin/*.dll")
add_custom_command(TARGET PhoneMonitor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} "${LIBUSB_DIR}/VS2022/MS64/dll/libusb-1.0.dll" $<TARGET_FILE_DIR:PhoneMonitor>
)
