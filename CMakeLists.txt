cmake_minimum_required(VERSION 3.16)
project(kindle-mtp C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBMTP REQUIRED IMPORTED_TARGET libmtp)

add_executable(kindle-mtp src/kindle_mtp.c)
target_link_libraries(kindle-mtp PRIVATE PkgConfig::LIBMTP)

if(MSVC)
  message(FATAL_ERROR "kindle-mtp requiere cabeceras POSIX (<dirent.h>); en Windows compila con MSYS2/MinGW (ver docs/windows.md)")
endif()

include(GNUInstallDirs)
install(TARGETS kindle-mtp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
