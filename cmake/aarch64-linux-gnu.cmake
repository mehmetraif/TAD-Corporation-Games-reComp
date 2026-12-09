# Linux arm64 (a Raspberry Pi's 64-bit OS) from Linux x86_64 with Debian's or
# Ubuntu's cross compiler (g++-aarch64-linux-gnu). SDL's video and sound come
# from the arm64 development packages, installed beside the host's with
# dpkg --add-architecture arm64 (libx11-dev:arm64, libwayland-dev:arm64,
# libdrm-dev:arm64, libgbm-dev:arm64, libegl-dev:arm64, libgles-dev:arm64,
# libasound2-dev:arm64, libpipewire-0.3-dev:arm64, libudev-dev:arm64 ...).
# cmake -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-linux-gnu.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(TOOLCHAIN_PREFIX aarch64-linux-gnu)
set(CMAKE_C_COMPILER ${TOOLCHAIN_PREFIX}-gcc)
set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PREFIX}-g++)
set(CMAKE_LIBRARY_ARCHITECTURE ${TOOLCHAIN_PREFIX})
set(CMAKE_FIND_ROOT_PATH /usr/${TOOLCHAIN_PREFIX})
# Programs (wayland-scanner) are the host's; libraries and headers the arm64
# ones, in the cross root or the multiarch folders.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
set(ENV{PKG_CONFIG_LIBDIR} /usr/lib/${TOOLCHAIN_PREFIX}/pkgconfig:/usr/share/pkgconfig)
# No C++ runtime to install beside the programs: glibc is the only library.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++")
