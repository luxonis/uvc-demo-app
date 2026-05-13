cmake_minimum_required(VERSION 3.20)

project(StillCaptureApp LANGUAGES CXX)

add_executable(StillCaptureApp WIN32
    src/app_ui.cpp
    src/app_utils.cpp
    src/camera_controls.cpp
    src/main.cpp
)

target_compile_features(StillCaptureApp PRIVATE cxx_std_17)

target_compile_definitions(StillCaptureApp PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(StillCaptureApp PRIVATE
    comctl32
    mf
    mfplat
    mfreadwrite
    mfuuid
    ole32
)
