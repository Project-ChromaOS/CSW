cmake_minimum_required(VERSION 3.20)
project(csw CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(CSW_BUILD_KERNEL "Build static user-mode NT kernel (csw-kernel / pocketnt)" ON)
option(CSW_BUILD_SETUP  "Build Windows ESD/ISO/WIM installer (csw-setup / pntsetup)" ON)
option(CSW_BUILD_HOST_DRIVERS "Build dynamic host GPU & PipeWire audio daemons (csw-gpu, csw-sound)" OFF)

if(CSW_BUILD_KERNEL)
  file(GLOB POCKETNT_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.S src/nt/*.cpp src/win32k/*.cpp)
  add_executable(csw-kernel ${POCKETNT_SOURCES})
  # x18 holds the Windows TEB while Windows code runs; the kernel must never use it.
  target_compile_options(csw-kernel PRIVATE -ffixed-x18 -fno-sanitize=shadow-call-stack
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fno-rtti)
  # Static, so the only host code the seccomp filter lets through is this binary and the vDSO.
  if(ANDROID)
    target_link_options(csw-kernel PRIVATE -static -Wl,-z,noexecstack -Wl,--image-base=0x1F00000000)
  else()
    # On 48-bit VA ARM64 Linux (ChromaOS), static-PIE maps at ELF_ET_DYN_BASE (~0xaaaa...),
    # completely above Windows' 128 TB user VA (0x0..0x7FFFFFFEFFFF) with zero PT_INTERP.
    target_compile_options(csw-kernel PRIVATE -fPIE)
    target_link_options(csw-kernel PRIVATE -fPIE -pie -static -Wl,-z,noexecstack -s)
  endif()
endif()

if(CSW_BUILD_SETUP)
  file(GLOB PNTSETUP_SOURCES CONFIGURE_DEPENDS ../setup/*.cpp)
  add_executable(csw-setup ${PNTSETUP_SOURCES})
  target_compile_options(csw-setup PRIVATE -O2 -Wall -Wextra)
  target_link_options(csw-setup PRIVATE -static -s)
endif()

if(ANDROID)
  file(GLOB PNTGPU_SOURCES CONFIGURE_DEPENDS ../driver/gpu/*.cpp)
  add_executable(pntgpu ${PNTGPU_SOURCES})
  target_compile_options(pntgpu PRIVATE --target=aarch64-linux-android33
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  target_link_options(pntgpu PRIVATE --target=aarch64-linux-android33 -static-libstdc++)
  target_link_libraries(pntgpu PRIVATE vulkan)

  add_executable(pntsound ../driver/sound/main.cpp)
  target_compile_options(pntsound PRIVATE -Wall -Wextra)
  target_link_options(pntsound PRIVATE -static-libstdc++)
  target_link_libraries(pntsound PRIVATE aaudio log)
elseif(CSW_BUILD_HOST_DRIVERS)
  file(GLOB PNTGPU_SOURCES CONFIGURE_DEPENDS ../driver/gpu/*.cpp)
  add_executable(csw-gpu ${PNTGPU_SOURCES})
  target_compile_options(csw-gpu PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  target_link_libraries(csw-gpu PRIVATE vulkan pthread)

  add_executable(csw-sound ../driver/sound/main.cpp)
  target_compile_options(csw-sound PRIVATE -O2 -Wall -Wextra)
  target_link_libraries(csw-sound PRIVATE dl pthread)
endif()
