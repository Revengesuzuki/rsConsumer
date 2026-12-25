cmake_minimum_required(VERSION 3.20)
project(rsConsumer VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(WARNING "rsConsumer has only been run on Linux so far")
endif()

add_library(rsconsumer_core STATIC
  src/author.cpp
  src/check.cpp
  src/cmake_files.cpp
  src/consumer.cpp
  src/includes.cpp
  src/process.cpp
  src/report.cpp
  src/text.cpp)
target_include_directories(rsconsumer_core PUBLIC src)
target_compile_definitions(rsconsumer_core PUBLIC RSCONSUMER_VERSION="${PROJECT_VERSION}")
target_compile_options(rsconsumer_core PRIVATE -Wall -Wextra)

add_executable(rsconsumer src/main.cpp)
target_link_libraries(rsconsumer PRIVATE rsconsumer_core)
target_compile_options(rsconsumer PRIVATE -Wall -Wextra)

include(GNUInstallDirs)
install(TARGETS rsconsumer)
install(FILES LICENSE NOTICE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
