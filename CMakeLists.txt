cmake_minimum_required(VERSION 3.16)
project(pose_display LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(
    CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/bin/
)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g")

include_directories(
	include/
)

add_library(NatNet SHARED IMPORTED)
set_target_properties(NatNet PROPERTIES
    IMPORTED_LOCATION "${CMAKE_SOURCE_DIR}/vendor/NatNet_SDK_4.3_ubuntu/lib/libNatNet.so"
    INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/vendor/NatNet_SDK_4.3_ubuntu/include"
)

add_library(Raylib SHARED IMPORTED)
set_target_properties(Raylib PROPERTIES
    IMPORTED_LOCATION "${CMAKE_SOURCE_DIR}/vendor/raylib/libraylib.a"
    INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/vendor/raylib"
)

add_executable(${CMAKE_PROJECT_NAME}
    src/main.cpp
)

target_link_libraries(${CMAKE_PROJECT_NAME}
    PRIVATE NatNet
    Raylib
    dl
    pthread
    m
)

set(OPTITRACK_SENDER optitrack_sender)
add_executable(${OPTITRACK_SENDER}
    src/optitrack_sender.cpp
)

target_link_libraries(${OPTITRACK_SENDER}
    m
    NatNet
)
