cmake_minimum_required(VERSION 3.16)
project(http_stress LANGUAGES CXX)

find_package(CURL REQUIRED)

add_executable(http_stress main.cpp)
target_compile_features(http_stress PRIVATE cxx_std_17)
target_link_libraries(http_stress PRIVATE CURL::libcurl)

if(MSVC)
  target_compile_options(http_stress PRIVATE /W4)
else()
  target_compile_options(http_stress PRIVATE -Wall -Wextra -Wpedantic)
endif()
