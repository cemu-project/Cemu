cmake_minimum_required(VERSION 3.22.1)
project(cemu_android_native LANGUAGES CXX)

add_library(cemu_android SHARED
    src/main/cpp/vulkan_surface_check.cpp
)

target_compile_features(cemu_android PRIVATE cxx_std_17)
target_compile_definitions(cemu_android PRIVATE VK_USE_PLATFORM_ANDROID_KHR)
target_compile_options(cemu_android PRIVATE -Wall -Wextra -Werror)

find_library(android-lib android REQUIRED)
find_library(log-lib log REQUIRED)
find_library(vulkan-lib vulkan REQUIRED)

target_link_libraries(cemu_android PRIVATE
    ${android-lib}
    ${log-lib}
    ${vulkan-lib}
)
