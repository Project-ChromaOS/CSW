cmake_minimum_required(VERSION 3.20)
project(csw_chromaos_host CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 1. Native Vulkan D3D11 GPU server (connects directly to ChromaVK Adreno 830!)
file(GLOB CSW_GPU_SOURCES CONFIGURE_DEPENDS ../driver/gpu/*.cpp)
add_executable(csw-gpu ${CSW_GPU_SOURCES})
target_compile_options(csw-gpu PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(csw-gpu PRIVATE vulkan pthread)

# 1b. Native Vulkan ICD daemon (for Windows Vulkan programs)
add_library(pntvk_bridge STATIC
  ../driver/vulkan/server_dispatch.cpp
  ../driver/vulkan/daemon_loop.cpp
  ../driver/vulkan/icd_client.cpp)
target_compile_options(pntvk_bridge PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -fno-rtti)
add_executable(csw-vk ../driver/vulkan/main.cpp ../driver/vulkan/triangle.cpp)
target_compile_options(csw-vk PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fno-rtti)
target_link_libraries(csw-vk PRIVATE pntvk_bridge vulkan pthread)

# 2. Native PipeWire/PulseAudio sound daemon (zero extra -devel deps via dlopen)
add_executable(csw-sound ../driver/sound/main.cpp)
target_compile_options(csw-sound PRIVATE -O2 -Wall -Wextra)
target_link_libraries(csw-sound PRIVATE dl pthread)

# 3. Native Qt6 Wayland/KWin display, IME, clipboard & seamless window frontend
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
add_executable(csw-display csw_display.cpp)
target_compile_options(csw-display PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(csw-display PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
