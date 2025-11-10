cmake_minimum_required(VERSION 3.22)
project(zxing_rest CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build static libraries (so we don't need libZXing.so at runtime)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

include(FetchContent)

# Fetch ZXing
FetchContent_Declare(
        zxingcpp
        GIT_REPOSITORY https://github.com/zxing-cpp/zxing-cpp.git
        GIT_TAG        v2.2.0
        GIT_SHALLOW    TRUE
)

# Populate and add ONLY the 'core' subdirectory
FetchContent_GetProperties(zxingcpp)
if(NOT zxingcpp_POPULATED)
    FetchContent_Populate(zxingcpp)
    add_subdirectory(${zxingcpp_SOURCE_DIR}/core ${zxingcpp_BINARY_DIR}/core)
endif()

add_executable(zxing-rest
        src/main.cpp
)

target_include_directories(zxing-rest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Link ZXing core
target_link_libraries(zxing-rest PRIVATE ZXing::ZXing)

# Linux: pthread for cpp-httplib if needed
if(UNIX AND NOT APPLE)
    target_link_libraries(zxing-rest PRIVATE pthread)
endif()

# (Optional) make the C++ runtime static too:
# target_link_options(zxing-rest PRIVATE -static-libstdc++ -static-libgcc)
