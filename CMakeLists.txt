cmake_minimum_required(VERSION 3.20)
project(GPUToggle LANGUAGES CXX)

if(NOT MSVC)
  message(FATAL_ERROR "Build with Visual Studio (MSVC), x64.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static runtime, so the exe runs without the VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(GPUToggle WIN32 main.cpp)
target_link_libraries(GPUToggle PRIVATE setupapi cfgmgr32 shell32 user32)
target_link_options(GPUToggle PRIVATE
  "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
