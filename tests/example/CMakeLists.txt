# A small healthy library. CI checks it with the action.
cmake_minimum_required(VERSION 3.20)
project(toy VERSION 1.0 LANGUAGES CXX)

add_library(toy toy.cpp)
add_library(toy::toy ALIAS toy)
set_target_properties(toy PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_include_directories(toy PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)

install(TARGETS toy EXPORT toyTargets)
install(DIRECTORY include/ DESTINATION include)
install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)
install(FILES toyConfig.cmake DESTINATION lib/cmake/toy)
configure_file(toy.pc.in toy.pc @ONLY)
install(FILES ${PROJECT_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)
