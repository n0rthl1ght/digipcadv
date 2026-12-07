cmake_minimum_required(VERSION 3.16)
project(digiadv_reconstructed LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_library(digiadv_reconstructed
  src/digiadv_catalog.cpp
  src/digiadv_local.cpp
  src/digiadv_model.cpp
  src/digiadv_protocol.cpp
)
target_include_directories(digiadv_reconstructed PUBLIC include)
target_compile_options(digiadv_reconstructed PRIVATE -Wall -Wextra -Wpedantic)
