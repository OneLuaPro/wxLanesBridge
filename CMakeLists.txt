# MIT License
#
# Copyright (c) 2026 Kritzel Kratzel.
#
# Permission is hereby granted, free of charge, to any person obtaining a copy of
# this software and associated documentation files (the "Software"), to deal in 
# the Software without restriction, including without limitation the rights to 
# use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
# the Software, and to permit persons to whom the Software is furnished to do so,
# subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all 
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
# ------------------------------------------------------------------------------
# CMake for wxLanesBridge
# ------------------------------------------------------------------------------
# Setup with Visual Studio 17 2022 generator for x64
# ------------------------------------------------------------------------------
# Visual Studio is a mutlti-configuration generator
# https://stackoverflow.com/questions/24460486/
#
# Basic instructions for out-of-source build
# ------------------------------------------
# mkdir build && cd build
# cmake .. -G "Visual Studio 17 2022" -A x64
# cmake --build . --config Release
# cmake --install . --config Release
# 
# Available architectures (-A ...) are: Win32, x64, ARM, ARM64
#
# Basic instructions for out-of-source build on Linux (gcc or clang)
# ------------------------------------------------------------------
# Needs Lua from https://github.com/OneLuaPro/lua, here in $HOME/lua-5.5, and the
# wxWidgets which wxLua uses, shared or static. The script wx-config tells where
# it is and how to link it. For another one than that of the system add
# -DwxWidgets_CONFIG_EXECUTABLE=<prefix>/bin/wx-config
# mkdir build && cd build
# cmake .. -DLUA_HINTS=$HOME/lua-5.5 -DCMAKE_INSTALL_PREFIX=$HOME/lua-5.5
# cmake --build .
# cmake --install .

# ------------------------------------------------------------------------------
# General definitions
cmake_minimum_required(VERSION 3.23...3.31 FATAL_ERROR)

# ------------------------------------------------------------------------------
# find liblua installation and version info
if(NOT LUA_HINTS)
  if(WIN32)
    set(LUA_HINTS "c:/Apps")
  endif()
endif()
find_package(liblua REQUIRED CONFIG HINTS ${LUA_HINTS})
if(liblua_FOUND)
  message(STATUS "liblua version        : ${liblua_VERSION}")
  message(STATUS "liblua install prefix : ${LIBLUA_INSTALLDIR}")
  message(STATUS "liblua include dir    : ${LIBLUA_INCLUDEDIR}")
  message(STATUS "liblua lib dir        : ${LIBLUA_LIBDIR}")
else()
  message(FATAL_ERROR "Unable to find liblua version ${liblua_VERSION}.")
endif()
# Note: liblua_VERSION is set by find_package() directly. LIBLUA_INSTALLDIR,
# LIBLUA_INCLUDEDIR and LIBLUA_LIBDIR are set by libluaConfigVersion.cmake in
# <prefix>/share/cmake/liblua.

# ------------------------------------------------------------------------------
# Installation prefix directory - automatically set from find_package()
# Needs to be defined before project definition statement - for whatever reason
if(NOT CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX ${LIBLUA_INSTALLDIR})
endif()

# ------------------------------------------------------------------------------
# Project defintion
project(wxLanesBridge CXX)

# ------------------------------------------------------------------------------
# Other settings
set(CMAKE_VERBOSE_MAKEFILE ON)
if(NOT CMAKE_BUILD_TYPE)
  # Visual Studio generators irgore this setting
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
# create valiable with upper-case content out of CMAKE_BUILD_TYPE
string(TOUPPER ${CMAKE_BUILD_TYPE} CMAKE_BUILD_TYPE_UC)

# ------------------------------------------------------------------------------
# Setup GNU-alike installatin directories. Lua looks into "lib" on all systems,
# not into "lib64" or "lib/x86_64-linux-gnu".
set(CMAKE_INSTALL_LIBDIR "lib" CACHE PATH "Object code libraries (lib)")
include (GNUInstallDirs)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
set(INSTALL_LIBDIR
  ${CMAKE_INSTALL_LIBDIR} CACHE PATH "Installation directory for libraries")
set(INSTALL_BINDIR
  ${CMAKE_INSTALL_BINDIR} CACHE PATH "Installation directory for executables")
set(INSTALL_INCLUDEDIR
  ${CMAKE_INSTALL_INCLUDEDIR} CACHE PATH "Installation directory for header files")
set(INSTALL_DOCDIR
  ${CMAKE_INSTALL_DOCDIR} CACHE PATH "Installation directory for documentation")
set(INSTALL_MANDIR
  ${CMAKE_INSTALL_MANDIR} CACHE PATH "Installation directory for manpages")
set(INSTALL_DATAROOTDIR
  ${CMAKE_INSTALL_DATAROOTDIR} CACHE PATH "Installation directory for data")
# Lua-specific installation dirs
set(INSTALL_TOP_CDIR
  ${INSTALL_LIBDIR}/lua/${liblua_VERSION_MAJOR}.${liblua_VERSION_MINOR})
set(INSTALL_TOP_LDIR
  ${INSTALL_DATAROOTDIR}/lua/${liblua_VERSION_MAJOR}.${liblua_VERSION_MINOR})

# ------------------------------------------------------------------------------
# Report to user
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ compiler flags: ${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${CMAKE_BUILD_TYPE_UC}}")

# ------------------------------------------------------------------------------
# wxLanesBridge.dll or wxLanesBridge.so
add_library(wxLanesBridge SHARED)
set_target_properties(wxLanesBridge PROPERTIES PREFIX "")
# setup lua include directory
target_include_directories(wxLanesBridge PRIVATE ${LIBLUA_INCLUDEDIR})
# plattform-independend sources
target_sources(wxLanesBridge PRIVATE src/wxLanesBridge.cpp)
# setup platform-specific sources, compile and linker options
if(WIN32 AND NOT MinGW)
  # wxWidgets is installed next to Lua, its setup.h is in include/msvc
  target_include_directories(wxLanesBridge PRIVATE ${LIBLUA_INCLUDEDIR}/msvc)
  # Important definitions for DLL and symbol export
  target_compile_definitions(wxLanesBridge PRIVATE
    LUA_BUILD_AS_DLL LUA_LIB
    _WINDLL _WIN32 _CRT_SECURE_NO_WARNINGS
    UNICODE _UNICODE __WXMSW__
  )
  # We silently assume all libs are available with headers and static lib
  target_link_directories(wxLanesBridge PRIVATE
    ${LIBLUA_LIBDIR}
    ${LIBLUA_LIBDIR}/vc_x64_lib
  )
  target_link_libraries(wxLanesBridge PRIVATE liblua wx wxbase32u)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # The bridge needs the library "base" only, so it does not depend on GTK.
  find_package(wxWidgets REQUIRED COMPONENTS base)
  message(STATUS "wxWidgets version     : ${wxWidgets_VERSION_STRING}")
  message(STATUS "wxWidgets libraries   : ${wxWidgets_LIBRARIES}")
  target_include_directories(wxLanesBridge SYSTEM PRIVATE ${wxWidgets_INCLUDE_DIRS})
  target_compile_definitions(wxLanesBridge PRIVATE ${wxWidgets_DEFINITIONS})
  target_compile_options(wxLanesBridge PRIVATE ${wxWidgets_CXX_FLAGS})
  target_link_directories(wxLanesBridge PRIVATE ${wxWidgets_LIBRARY_DIRS})
  # The Lua API comes from the interpreter that loads wxLanesBridge.so
  target_link_libraries(wxLanesBridge PRIVATE ${wxWidgets_LIBRARIES} ${CMAKE_DL_LIBS})
  # A static wxWidgets stays private, wx.so has a copy of its own.
  target_link_options(wxLanesBridge PRIVATE "LINKER:--exclude-libs,ALL")
else()
  message(FATAL_ERROR "wxLanesBridge is not implemented for this platform.")
endif()
# Install
install(TARGETS wxLanesBridge
  RUNTIME DESTINATION ${INSTALL_TOP_CDIR}
  LIBRARY DESTINATION ${INSTALL_TOP_CDIR}
)

# ------------------------------------------------------------------------------
# Create docs with ldoc from CMAKE_INSTALL_PREFIX, on Windows only
if(NOT WIN32)
  return()
endif()
set(LDOC_EXE "${CMAKE_INSTALL_PREFIX}/bin/ldoc.exe")
set(DOC_INST_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen-docs")
add_custom_target(docs
  COMMENT "Generate documentation ..."
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  COMMAND ${LDOC_EXE} . -d "${DOC_INST_DIR}"
)
add_dependencies(wxLanesBridge docs)

# ------------------------------------------------------------------------------
# Install 
install(
  DIRECTORY ${DOC_INST_DIR}/
  DESTINATION ${INSTALL_DOCDIR}
)
