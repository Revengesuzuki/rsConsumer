cmake_minimum_required(VERSION 3.20)
project(rsConsumer VERSION 3.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Without DLLs of the compiler, which Windows could take from the folder where
# rsconsumer is started.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(WIN32)
  set(process_kind windows)
else()
  set(process_kind posix)
endif()

if(MSVC)
  set(warnings /W4 /utf-8 /MP)  # /MP compiles in parallel
else()
  set(warnings -Wall -Wextra)
endif()

add_library(rsconsumer_core STATIC
  src/author.cpp
  src/check.cpp
  src/cmake_files.cpp
  src/commands.cpp
  src/compiler.cpp
  src/consumer.cpp
  src/elf_files.cpp
  src/forgotten.cpp
  src/header_files.cpp
  src/includes.cpp
  src/pkgconfig.cpp
  src/previous.cpp
  src/process_${process_kind}.cpp
  src/report.cpp
  src/subproject.cpp
  src/text.cpp)
target_include_directories(rsconsumer_core PUBLIC src)
find_package(Threads REQUIRED)
target_link_libraries(rsconsumer_core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(rsconsumer_core PUBLIC advapi32)  # the registry
endif()
target_compile_definitions(rsconsumer_core PUBLIC RSCONSUMER_VERSION="${PROJECT_VERSION}")
target_compile_options(rsconsumer_core PRIVATE ${warnings})
if(MSVC)
  target_compile_definitions(rsconsumer_core PRIVATE _CRT_SECURE_NO_WARNINGS)  # getenv
endif()
# Every program gets the manifest, the tests too.
if(MSVC)
  target_sources(rsconsumer_core INTERFACE "${PROJECT_SOURCE_DIR}/src/windows.manifest")
elseif(WIN32)
  enable_language(RC)
  target_sources(rsconsumer_core INTERFACE "${PROJECT_SOURCE_DIR}/src/windows.rc")
endif()

add_executable(rsconsumer src/main.cpp)
target_link_libraries(rsconsumer PRIVATE rsconsumer_core)
target_compile_options(rsconsumer PRIVATE ${warnings})
if(MINGW)
  # Else Windows could take libstdc++-6.dll from the folder where rsconsumer is started.
  target_link_options(rsconsumer PRIVATE -static)
endif()

include(GNUInstallDirs)
install(TARGETS rsconsumer)
install(FILES LICENSE NOTICE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
