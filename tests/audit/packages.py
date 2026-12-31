#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Small packages with an expected answer: python3 packages.py FOLDER RSCONSUMER [START]

p(name, exit code, name of a finding or note, ...) writes a package to FOLDER.
With START, only those whose name starts with it are tried.
The answers were written down before the first run. Four had to be corrected
after it: c05, c19, c25 and e19. Needs Linux with GCC 13.
"""
import os, subprocess, sys

folder, tool = sys.argv[1], os.path.abspath(sys.argv[2])
P={}
H='cmake_minimum_required(VERSION 3.23)\nproject(toy VERSION 1.2.3 LANGUAGES C CXX)\ninclude(GNUInstallDirs)\ninclude(CMakePackageConfigHelpers)\n'
L='add_library(toy %s toy.cpp)\nadd_library(toy::toy ALIAS toy)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)\n'
I='install(TARGETS toy %s EXPORT toyTargets)\n'
D='install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})\n'
E='''install(EXPORT toyTargets NAMESPACE toy:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)
configure_package_config_file(cfg.in ${PROJECT_BINARY_DIR}/toyConfig.cmake INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)
write_basic_package_version_file(${PROJECT_BINARY_DIR}/toyConfigVersion.cmake COMPATIBILITY SameMajorVersion)
install(FILES ${PROJECT_BINARY_DIR}/toyConfig.cmake ${PROJECT_BINARY_DIR}/toyConfigVersion.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)
'''
C='@PACKAGE_INIT@\n%sinclude("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\ncheck_required_components(toy)\n'
F={'toy.cpp':'#include <toy/toy.h>\nint toy(){return 1;}\n','include/toy/toy.h':'#pragma once\nint toy();\n'}
def p(n,code,kind='',kind2='STATIC',mid='',more={},dep='',inst='',d=D,args='',lib=None,exp=E):
    P[n]=(code,kind,args); f={**F,'CMakeLists.txt':H+(lib if lib else L%kind2)+mid+('' if 'FILE_SET HEADERS)' in exp else I%inst)+d+exp,'cfg.in':C%dep,**more}
    for k,v in f.items():
        q=f'{folder}/{n}/{k}'; os.makedirs(os.path.dirname(q),exist_ok=True); open(q,'w').write(v)
p('a01',0)
p('a02',0,mid='find_package(Threads REQUIRED)\ntarget_link_libraries(toy PUBLIC Threads::Threads)\n',dep='include(CMakeFindDependencyMacro)\nfind_dependency(Threads)\n')
FS='target_sources(toy PUBLIC FILE_SET HEADERS BASE_DIRS include FILES include/toy/toy.h)\n'
p('a03',0,mid=FS,d='',exp=E.replace('install(EXPORT','install(TARGETS toy EXPORT toyTargets FILE_SET HEADERS)\ninstall(EXPORT',1),lib='add_library(toy STATIC toy.cpp)\n')
XH={'include/toy/toy.h':'#pragma once\n#include <toy/toy_export.h>\nTOY_EXPORT int toy();\n'}
GX='include(GenerateExportHeader)\ngenerate_export_header(toy EXPORT_FILE_NAME gen/toy/toy_export.h)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/gen>)\n'
p('a04',1,'missing-header',kind2='SHARED',mid=GX,more=XH)
p('a05',0,kind2='SHARED',mid=GX,more=XH,d=D+'install(DIRECTORY ${PROJECT_BINARY_DIR}/gen/ DESTINATION include)\n')
p('a06',0,mid='target_compile_definitions(toy PRIVATE TOY_BUILD)\n',more={'include/toy/toy.h':'#pragma once\n#ifdef TOY_BUILD\n#define X 1\n#endif\nint toy();\n'})
p('a07',1,'needs-author-flags',mid='target_compile_definitions(toy PRIVATE TOY_API=)\n',more={'include/toy/toy.h':'#pragma once\nTOY_API int toy();\n'})
p('a08',1,'fixed-prefix',lib='add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_PREFIX}/include>)\n')
CORE='add_library(core STATIC core.cpp)\nset_target_properties(core PROPERTIES POSITION_INDEPENDENT_CODE ON)\n'
CC={'core.cpp':'int core(){return 2;}\n','toy.cpp':'#include <toy/toy.h>\nint core();\nint toy(){return core();}\n'}
p('a09',0,kind2='SHARED',mid=CORE+'target_link_libraries(toy PRIVATE core)\n',more=CC)
p('a10',2,mid=CORE+'target_link_libraries(toy PRIVATE core)\n',more=CC)
p('a11',1,'undefined-symbols',mid=CORE+'target_link_libraries(toy PRIVATE $<BUILD_INTERFACE:core>)\n',more=CC)
p('a12',0,mid='add_library(obj OBJECT core.cpp)\ntarget_sources(toy PRIVATE $<TARGET_OBJECTS:obj>)\n',more=CC)
p('a13',0,mid='target_precompile_headers(toy PRIVATE <vector> <string>)\n')
p('a14',0,mid='configure_file(toy.pc.in toy.pc @ONLY)\ninstall(FILES ${PROJECT_BINARY_DIR}/toy.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)\n',more={'toy.pc.in':'prefix=${pcfiledir}/../..\nName: toy\nDescription: t\nVersion: @PROJECT_VERSION@\nLibs: -L${prefix}/lib -ltoy\nCflags: -I${prefix}/include\n'})
p('a15',0,mid='target_compile_features(toy PUBLIC cxx_std_23)\n',more={'include/toy/toy.h':'#pragma once\n#include <expected>\nstd::expected<int,int> t2();\nint toy();\n'})
p('a16',0,'needs-author-flags',mid='target_compile_features(toy PRIVATE cxx_std_20)\n',more={'include/toy/toy.h':'#pragma once\n#include <concepts>\ntemplate<std::integral T> T id(T t){return t;}\nint toy();\n'})
p('a17',0,lib='add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include/toy-1>)\n',d='install(DIRECTORY include/ DESTINATION include/toy-1)\n')
p('a18',1,'config-not-found',args='-- -DCMAKE_INSTALL_LIBDIR=libs')
p('a19',0,lib='add_subdirectory(src)\n',more={'src/CMakeLists.txt':'add_library(toy STATIC ../toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\n'})
p('a20',0,lib='add_library(toy STATIC toy.c)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\n',more={'toy.c':'#include <toy/toy.h>\nint toy(void){return 1;}\n','include/toy/toy.h':'#pragma once\n#ifdef __cplusplus\nextern "C" {\n#endif\nint toy(void);\n#ifdef __cplusplus\n}\n#endif\n'})
p('a21',0,mid='add_library(gui STATIC core.cpp)\ninstall(TARGETS gui EXPORT toyGui)\ninstall(EXPORT toyGui NAMESPACE toy:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)\n',more={'core.cpp':'int core(){return 2;}\n','cfg.in':'@PACKAGE_INIT@\ninclude("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\nforeach(c IN LISTS toy_FIND_COMPONENTS)\n  if(c STREQUAL "gui")\n    include("${CMAKE_CURRENT_LIST_DIR}/toyGui.cmake")\n    set(toy_gui_FOUND TRUE)\n  endif()\nendforeach()\ncheck_required_components(toy)\n'},args='--components gui')
p('a22',1,'missing-header',more={'include/toy/toy.h':'#pragma once\n#include "detail/a.h"\nint toy();\n','include/toy/detail/a.h':'#pragma once\n'},d='install(FILES include/toy/toy.h DESTINATION include/toy)\n')
p('a23',0,more={'include/toy/sub/b.h':'#pragma once\n#include "../toy.h"\n'})
p('a24',1,'missing-header',more={'include/toy/toy.h':'#pragma once\n#include "../../src/impl.h"\nint toy();\n','src/impl.h':'#pragma once\n'})
TH='find_package(Threads REQUIRED)\n'; FD='include(CMakeFindDependencyMacro)\nfind_dependency(Threads)\n'
CC={'core.cpp':'int core(){return 2;}\n','toy.cpp':'#include <toy/toy.h>\nint core();\nint toy(){return core();}\n'}
p('b01',0,kind2='SHARED',mid='add_library(toy_static STATIC toy.cpp)\ntarget_include_directories(toy_static PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\ninstall(TARGETS toy_static EXPORT toyTargets)\n')
p('b03',1,'forgotten-dependency',lib='add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n',mid=TH+'target_link_libraries(toy INTERFACE Threads::Threads)\n')
p('b04',1,'forgotten-dependency',mid=TH+'target_link_libraries(toy PUBLIC Threads::Threads)\n',more={'cfg.in':'@PACKAGE_INIT@\nif(toy_FIND_REQUIRED)\nendif()\ninclude("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\nif(NOT TARGET toy::toy)\n  include(CMakeFindDependencyMacro)\n  find_dependency(Threads)\nendif()\n'})
p('b05',0,mid='set(CMAKE_DEBUG_POSTFIX d)\nset_target_properties(toy PROPERTIES DEBUG_POSTFIX d)\n',args='-- -DCMAKE_BUILD_TYPE=Debug')
p('b06',0,exp=E.replace('/toyConfig.cmake','/ToyConfig.cmake').replace('toyConfigVersion','ToyConfigVersion').replace('DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy','DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Toy'),more={'cfg.in':'@PACKAGE_INIT@\ninclude("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\n'})
p('b07',0,more={'include/toy/toy.h':'#pragma once\n#ifdef _WIN32\n#include <windows.h>\n#include "win/odd.h"\n#endif\nint toy();\n'})
p('b08',1,'missing-header',d='install(DIRECTORY include/ DESTINATION include FILES_MATCHING PATTERN "*.h")\n',more={'include/toy/toy.h':'#pragma once\nint toy();\n#include "toy.inl"\n','include/toy/toy.inl':'inline int t3(){return 3;}\n'})
p('b09',1,'missing-header',mid='configure_file(v.in gen/toy/version.h)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/gen>)\ninstall(FILES ${PROJECT_BINARY_DIR}/gen/toy/version.h DESTINATION include)\n',more={'v.in':'#define V "@PROJECT_VERSION@"\n','include/toy/toy.h':'#pragma once\n#include <toy/version.h>\nint toy();\n'})
B='add_library(net STATIC core.cpp)\ntarget_link_libraries(net PUBLIC toy)\ninstall(TARGETS net EXPORT netTargets)\ninstall(EXPORT netTargets NAMESPACE net:: DESTINATION lib/cmake/net)\ninstall(FILES netConfig.cmake DESTINATION lib/cmake/net)\n'
p('b10',0,mid=B,more={'core.cpp':'int core(){return 2;}\n','netConfig.cmake':'include(CMakeFindDependencyMacro)\nfind_dependency(toy)\ninclude("${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake")\n'})
p('b11',1,'forgotten-dependency',mid=B,more={'core.cpp':'int core(){return 2;}\n','netConfig.cmake':'include("${CMAKE_CURRENT_LIST_DIR}/netTargets.cmake")\n'})
p('b12',0,mid='target_sources(toy INTERFACE $<INSTALL_INTERFACE:$<INSTALL_PREFIX>/share/toy/extra.cpp>)\ninstall(FILES extra.cpp DESTINATION share/toy)\n',more={'extra.cpp':'int extra(){return 4;}\n'})
p('b14',0,mid='set_target_properties(toy PROPERTIES PUBLIC_HEADER include/toy/toy.h)\ninstall(TARGETS toy PUBLIC_HEADER DESTINATION include/toy)\n',d='')
p('b17',0,d=D+'export(EXPORT toyTargets NAMESPACE toy::)\n')
p('b18',0,mid='target_link_libraries(toy PUBLIC m)\n')
p('b19',0,'machine-path',mid='find_library(M m)\ntarget_link_libraries(toy PUBLIC ${M})\n')
p('b20',2,'',kind2='SHARED',mid='add_library(core SHARED core.cpp)\ntarget_link_libraries(toy PRIVATE $<BUILD_INTERFACE:core>)\n',more=CC)
p('b21',1,'documented-header',d='install(FILES include/toy/toy.h DESTINATION include/toy)\n',more={'include/toy/extra.h':'#pragma once\nint extra();\n','README.md':'# Toy\n\n```cpp\n#include <toy/extra.h>\nint main() { return extra(); }\n```\n'})
p('b22',0,more={'include/toy/more.hh':'#pragma once\n#include <toy/toy.h>\n','include/toy/x.hpp':'#pragma once\n#include "more.hh"\n'})
p('b23',0,mid='set_target_properties(toy PROPERTIES EXPORT_NAME core)\n')
p('b24',0,kind2='SHARED',mid='set_target_properties(toy PROPERTIES VERSION 1.2.3 SOVERSION 1)\n')
p('b25',0,mid='set_target_properties(toy PROPERTIES INTERPROCEDURAL_OPTIMIZATION ON)\n')
p('b26',0,kind2='SHARED',mid='set_target_properties(toy PROPERTIES CXX_VISIBILITY_PRESET hidden)\n')
p('c01',0,lib='add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\ntarget_compile_features(toy INTERFACE cxx_std_17)\n',more={'include/toy/toy.h':'#pragma once\n#include <optional>\ninline std::optional<int> toy(){return 1;}\n'})
p('c02',1,'missing-header',lib='add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n',d='install(FILES include/toy/toy.h DESTINATION include/toy)\n',more={'include/toy/toy.h':'#pragma once\n#include <toy/impl/x.hpp>\n','include/toy/impl/x.hpp':'inline int toy(){return 1;}\n'})
p('c03',0,lib='add_subdirectory(vendor/core)\n'+L%'STATIC',mid='target_link_libraries(toy PUBLIC core)\n',inst='core',more={'vendor/core/CMakeLists.txt':'add_library(core STATIC core.cpp)\ntarget_include_directories(core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\ninstall(DIRECTORY include/ DESTINATION include)\n','vendor/core/core.cpp':'int core(){return 2;}\n','vendor/core/include/core/core.h':'#pragma once\nint core();\n','include/toy/toy.h':'#pragma once\n#include <core/core.h>\nint toy();\n'})
p('c04',1,'targets-not-included',more={'cfg.in':'@PACKAGE_INIT@\ncheck_required_components(toy)\n'})
p('c05',1,'leaked-path',mid='target_compile_definitions(toy PUBLIC TOY_DATA="${PROJECT_SOURCE_DIR}/data")\n')
p('c06',1,'leaked-path',mid='file(WRITE ${PROJECT_BINARY_DIR}/toy.pc "Name: toy\\nDescription: t\\nVersion: 1.2.3\\nLibs: -ltoy\\nCflags: -I${PROJECT_SOURCE_DIR}/include\\n")\ninstall(FILES ${PROJECT_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)\n')
FM={'cmake/FindExt.cmake':'if(NOT TARGET ext::ext)\n  add_library(ext::ext INTERFACE IMPORTED)\nendif()\nset(Ext_FOUND TRUE)\n'}
FL='list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)\nfind_package(Ext REQUIRED)\ntarget_link_libraries(toy PUBLIC ext::ext)\n'
p('c07',1,'find-module-not-installed',mid=FL,more=FM,dep='include(CMakeFindDependencyMacro)\nfind_dependency(Ext)\n')
p('c08',0,mid=FL+'install(FILES cmake/FindExt.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)\n',more=FM,dep='include(CMakeFindDependencyMacro)\nlist(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")\nfind_dependency(Ext)\n')
p('c09',1,'no-config-file',exp='install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\n')
OV='install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)\ninstall(FILES toyConfig.cmake toyConfigVersion.cmake DESTINATION lib/cmake/toy)\n'
OC='include("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\n'
p('c10',1,'version-refused',exp=OV,more={'toyConfig.cmake':OC,'toyConfigVersion.cmake':'set(PACKAGE_VERSION 1.2.3)\nif(PACKAGE_FIND_VERSION VERSION_LESS PACKAGE_VERSION)\n  set(PACKAGE_VERSION_COMPATIBLE TRUE)\nendif()\n'})
p('c11',0,exp=OV,more={'toyConfig.cmake':OC,'toyConfigVersion.cmake':'set(PACKAGE_VERSION 1.2.3)\nif(NOT PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)\n  set(PACKAGE_VERSION_COMPATIBLE TRUE)\nendif()\n'})
p('c12',0,'changes-consumer',dep='set(CMAKE_CXX_STANDARD 20)\n')
p('c13',0,'second-find-package',dep='add_library(toy::extra INTERFACE IMPORTED)\n')
TF='function(toy_make out)\n  configure_file("${%s}/template.in" "${out}")\nendfunction()\n'
p('c14',1,'function-broken',mid='install(FILES template.in DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)\n',more={'template.in':'x\n'},dep=TF%'CMAKE_CURRENT_LIST_DIR')
p('c15',0,mid='install(FILES template.in DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)\n',more={'template.in':'x\n'},dep=TF%'CMAKE_CURRENT_FUNCTION_LIST_DIR')
p('c16',1,'wrong-include-dir',lib='add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include/toy-1>)\n')
p('c17',1,'headers-unreachable',lib='add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)\n')
p('c18',0,kind2='SHARED',mid='add_library(core SHARED core.cpp)\ntarget_link_libraries(toy PRIVATE core)\nset_target_properties(toy PROPERTIES INSTALL_RPATH $ORIGIN)\n',inst='core',more=CC)
AP='add_executable(app app.cpp)\ntarget_link_libraries(app PRIVATE toy)\ninstall(TARGETS app)\n'
AC={'app.cpp':'#include <toy/toy.h>\nint main(){return toy()-1;}\n'}
p('c19',0,'',kind2='SHARED',mid=AP,more=AC)
p('c20',0,kind2='SHARED',mid=AP+'set_target_properties(app PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")\n',more=AC)
p('c21',0,mid=AP.replace('app)\n','app COMPONENT tools)\n'),more=AC)
TG='target_link_libraries(toy PUBLIC $<$<CXX_COMPILER_ID:GNU>:Threads::Threads>)\n'
p('c22',1,'forgotten-dependency',mid=TH+TG)
p('c23',0,mid=TH+TG,dep=FD)
p('c24',0,'needs-language',mid='target_sources(toy INTERFACE $<INSTALL_INTERFACE:$<INSTALL_PREFIX>/share/toy/extra.c>)\ninstall(FILES extra.c DESTINATION share/toy)\n',more={'extra.c':'int extra(void){return 4;}\n'})
p('c25',1,'wrong-include-dir',d='')
p('c26',1,'fixed-prefix',more={'cfg.in':'set(toy_DIR_ "@CMAKE_INSTALL_PREFIX@/@CMAKE_INSTALL_LIBDIR@/cmake/toy")\ninclude("${toy_DIR_}/toyTargets.cmake")\n'})
p('c27',0,more={'include/toy/toy.h':'\ufeff#pragma once\n// ölçü, şeker, ığdır\n/* #include "gone.h" */\nint toy();\n'})
p('c28',1,'missing-header',d='install(FILES include/toy/toy.h DESTINATION include/toy)\n',more={'include/toy/toy.h':'#pragma once\n#if defined(__linux__)\n#include "os_linux.h"\n#else\n#include "os_other.h"\n#endif\nint toy();\n','include/toy/os_linux.h':'#pragma once\n','include/toy/os_other.h':'#pragma once\n'})
TW={'include/toy/toy.h':'#pragma once\n#include "config.h"\n#include "detail/a.h"\nint toy();\n','include/toy/config.h':'#pragma once\n#define TOY_A 1\n','include/toy/detail/a.h':'#pragma once\n#include "config.h"\nstatic_assert(TOY_B);\n','include/toy/detail/config.h':'#define TOY_B 1\n'}
p('c29',0,more=TW)
p('c30',1,'missing-header',more=TW,d='install(DIRECTORY include/ DESTINATION include PATTERN "detail/config.h" EXCLUDE)\n')

# The source as a part of another project. Written on 31 December 2026 for 1.0.0.
S='--subproject-only'
A='add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC include)\nadd_library(toy::toy ALIAS toy)\n'
def q(n,code,kind,text,more={},args=S):
    p(n,code,kind,args=args,more={'CMakeLists.txt':'cmake_minimum_required(VERSION 3.20)\n'+text,**more})
J='project(toy LANGUAGES CXX)\n'
VH={'v.in':'#define V 1\n','toy.cpp':'#include <toy/version.h>\nint toy(){return V;}\n'}
EX={'include/toy/toy.h':'#pragma once\n#include <expected>\nstd::expected<int,int> f();\nint toy();\n'}
q('d01',0,'',J+'configure_file(v.in gen/toy/version.h)\n'+A+'target_include_directories(toy PUBLIC ${PROJECT_BINARY_DIR}/gen)\n',{'v.in':'#define V 1\n','include/toy/toy.h':'#pragma once\n#include <toy/version.h>\nint toy();\n'})
q('d02',1,'subproject-target',J+'configure_file(v.in ${CMAKE_BINARY_DIR}/gen/toy/version.h)\n'+A+'target_include_directories(toy PUBLIC ${PROJECT_BINARY_DIR}/gen)\n',VH)
q('d03',0,'',J+'configure_file(v.in ${CMAKE_BINARY_DIR}/gen/toy/version.h)\n'+A+'target_include_directories(toy PUBLIC ${CMAKE_BINARY_DIR}/gen)\n',VH)
q('d04',1,'subproject-configure',J+'list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)\ninclude(Extra)\n'+A,{'cmake/Extra.cmake':'\n'})
q('d05',0,'',J+'list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)\ninclude(Extra)\n'+A,{'cmake/Extra.cmake':'\n'})
q('d06',1,'subproject-configure',J+'if(NOT CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)\n  message(FATAL_ERROR "not as a part")\nendif()\n'+A)
q('d07',1,'subproject-target',J+'set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -include ${CMAKE_SOURCE_DIR}/pre.h")\n'+A,{'pre.h':'\n'})
q('d08',0,'',J+'add_custom_command(OUTPUT gen.cpp COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/toy.cpp gen.cpp)\nadd_library(toy STATIC gen.cpp)\ntarget_include_directories(toy PUBLIC include)\n')
q('d09',0,'',J+'include_directories(include)\n'+A)
q('d10',1,'subproject-header',J+'add_subdirectory(src)\ninclude_directories(include)\n',{'src/CMakeLists.txt':'add_library(toy STATIC ../toy.cpp)\ntarget_include_directories(toy PRIVATE ../include)\n'})
q('d11',1,'subproject-header',J+'include_directories(include ${PROJECT_SOURCE_DIR}/more)\n'+A,{'more/more.h':'\n','include/toy/toy.h':'#pragma once\n#include <more.h>\nint toy();\n'})
q('d12',0,'needs-author-flags',J+'set(CMAKE_CXX_STANDARD 23)\n'+A,EX)
q('d13',0,'',J+'set(CMAKE_CXX_STANDARD 23)\n'+A+'target_compile_features(toy PUBLIC cxx_std_23)\n',EX)
q('d14',0,'changes-consumer',J+'set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)\n'+A)
q('d15',0,'',J+'if(NOT CMAKE_BUILD_TYPE)\n  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)\nendif()\nset(CMAKE_CXX_FLAGS "-O1")\nset(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin)\n'+A)
q('d16',0,'changes-consumer',J+'option(BUILD_SHARED_LIBS "" ON)\n'+A)
q('d17',0,'changes-consumer',J+'set(CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake PARENT_SCOPE)\n'+A)
q('d18',0,'builds-extras',J+A+'add_subdirectory(examples)\n',{'examples/CMakeLists.txt':'add_executable(show show.cpp)\ntarget_link_libraries(show toy)\n','examples/show.cpp':'#include <toy/toy.h>\nint main(){return toy();}\n'})
q('d19',0,'',J+A+'add_subdirectory(examples EXCLUDE_FROM_ALL)\ninclude(CTest)\nif(BUILD_TESTING)\n  add_subdirectory(tests)\nendif()\n',{'examples/CMakeLists.txt':'add_executable(show show.cpp)\n','examples/show.cpp':'int main(){}\n'})
q('d20',0,'',J+A+'add_executable(toyc app.cpp)\n',{'app.cpp':'int main(){}\n'})
q('d21',1,'subproject-build',J+A+'add_custom_target(copy ALL COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/data.txt out.txt)\n',{'data.txt':'x\n'})
q('d22',0,'subproject-build',J+A+'add_custom_target(bad ALL COMMAND ${CMAKE_COMMAND} -E copy gone.txt out.txt)\n')
q('d23',0,'',J+'add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE .)\n',{'toy.hpp':'#pragma once\n#include "toy_impl.hpp"\n','toy_impl.hpp':'#pragma once\n'})
q('d24',0,'',J+'add_subdirectory(a)\nadd_subdirectory(b)\n',{'a/CMakeLists.txt':'add_library(toy_a a.cpp)\nadd_library(toy::a ALIAS toy_a)\ntarget_include_directories(toy_a PUBLIC include)\n','a/a.cpp':'int a(){return 1;}\n','a/include/a.h':'int a();\n','b/CMakeLists.txt':'add_library(toy_b b.cpp)\nadd_library(toy::b ALIAS toy_b)\ntarget_link_libraries(toy_b PUBLIC toy::a)\ntarget_include_directories(toy_b PUBLIC include)\n','b/b.cpp':'#include <a.h>\nint b(){return a();}\n','b/include/b.h':'#include <a.h>\nint b();\n'})
q('d25',2,'',J+'add_library(toy MODULE toy.cpp)\ntarget_include_directories(toy PRIVATE include)\n')
q('d26',2,'','add_library(toy STATIC toy.cpp)\n')
q('d27',0,'writes-to-consumer',J+'file(WRITE ${CMAKE_SOURCE_DIR}/build_info.txt x)\n'+A)
q('d28',0,'',J+A+'if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)\n  add_custom_target(uninstall)\n  add_custom_target(docs)\nendif()\n')
q('d29',0,'',J+A+'return()\nmessage(FATAL_ERROR gone)\n')
q('d30',0,'','project(toy C)\nadd_library(toy SHARED toy.c)\ntarget_include_directories(toy PUBLIC include)\n',{'toy.c':'#include <toy/toy.h>\nint toy(void){return 1;}\n','include/toy/toy.h':'#ifndef T\n#define T\nint toy(void);\nstruct s { int class; };\n#endif\n'})
q('d31',0,'',J+'macro(add_library name)\n  _add_library(${name} ${ARGN})\nendmacro()\n'+A)
q('d32',1,'subproject-target',J+'link_directories(${CMAKE_SOURCE_DIR}/lib)\nadd_library(toy SHARED toy.cpp)\ntarget_include_directories(toy PUBLIC include)\ntarget_link_libraries(toy PRIVATE m_own)\n',{'lib/libm_own.so':'/* a script for the linker */ INPUT(-lm)\n'})

# A second round, after the mistake that d14 showed.
q('e01',0,'','cmake_minimum_required(VERSION 3.5...3.28)\n'+J+A)
q('e02',0,'',J+'set(TOY_ROOT ${CMAKE_CURRENT_LIST_DIR})\nadd_library(toy STATIC)\nadd_library(Toy::Core ALIAS toy)\ntarget_sources(toy PRIVATE ${TOY_ROOT}/toy.cpp)\ntarget_include_directories(toy PUBLIC ${TOY_ROOT}/include)\n')
q('e03',1,'subproject-target',J+'add_library(toy STATIC ${CMAKE_BINARY_DIR}/t.cpp)\nfile(COPY_FILE toy.cpp ${PROJECT_BINARY_DIR}/t.cpp)\ntarget_include_directories(toy PUBLIC include)\nset_source_files_properties(${CMAKE_BINARY_DIR}/t.cpp PROPERTIES GENERATED 1)\n')
q('e04',1,'subproject-configure',J+A+'configure_file(${CMAKE_SOURCE_DIR}/v.in v.h)\n',{'v.in':'x\n'})
q('e05',0,'',J+A+'configure_file(v.in ${CMAKE_BINARY_DIR}/v.h)\n',{'v.in':'x\n'})
q('e06',1,'subproject-header',J+'add_compile_definitions(TOY_API=)\n'+A,{'include/toy/toy.h':'#pragma once\nTOY_API int toy();\n'})
q('e07',0,'',J+A+'target_compile_definitions(toy PUBLIC TOY_API=)\n',{'include/toy/toy.h':'#pragma once\nTOY_API int toy();\n'})
q('e08',1,'subproject-target',J+'if(PROJECT_IS_TOP_LEVEL)\n  set(TOY_BUILD ON)\nendif()\noption(TOY_BUILD "" OFF)\nif(TOY_BUILD)\n'+A+'endif()\n')
q('e09',0,'',J+'add_library(toy OBJECT toy.cpp)\ntarget_include_directories(toy PUBLIC include)\nadd_library(all_of_toy STATIC $<TARGET_OBJECTS:toy>)\ntarget_link_libraries(all_of_toy PUBLIC toy)\nadd_library(toy::toy ALIAS all_of_toy)\n')
q('e10',0,'common-target-name',J+A+'add_custom_target(format COMMAND ${CMAKE_COMMAND} -E true)\n')
q('e11',0,'builds-extras',J+A+'add_executable(bench_toy app.cpp)\n',{'app.cpp':'int main(){}\n'})
q('e12',0,'',J+'option(TOY_TESTS "" ${PROJECT_IS_TOP_LEVEL})\n'+A+'if(TOY_TESTS)\n  add_executable(toy_tests app.cpp)\nendif()\n',{'app.cpp':'int main(){}\n'})
q('e13',0,'other-name',J+'add_library(toy STATIC toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)\ninstall(TARGETS toy EXPORT t)\ninstall(EXPORT t NAMESPACE Toy:: DESTINATION lib/cmake/toy)\n')
q('e14',0,'',J+'add_library(toy STATIC toy.cpp)\nset_target_properties(toy PROPERTIES EXPORT_NAME core)\nadd_library(Toy::core ALIAS toy)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)\ninstall(TARGETS toy EXPORT t)\ninstall(EXPORT t NAMESPACE Toy:: DESTINATION lib/cmake/toy)\n')
q('e15',1,'headers-unreachable',J+'add_library(toy INTERFACE)\nadd_library(toy::toy ALIAS toy)\n')
q('e16',1,'subproject-header',J+'include_directories(${PROJECT_SOURCE_DIR}/include)\nadd_library(toy STATIC toy.cpp)\nadd_library(toy::toy ALIAS toy)\n')
q('e17',0,'',J+'find_package(Threads REQUIRED)\n'+A+'target_link_libraries(toy PUBLIC Threads::Threads)\n')
q('e18',0,'',J+'add_library(ext INTERFACE IMPORTED)\nset_target_properties(ext PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${PROJECT_SOURCE_DIR}/ext)\n'+A+'target_link_libraries(toy PRIVATE ext)\n',{'ext/ext.h':'\n','toy.cpp':'#include <ext.h>\nint toy(){return 1;}\n'})
q('e19',0,'',J+'add_library(ext INTERFACE IMPORTED)\nset_target_properties(ext PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${PROJECT_SOURCE_DIR}/ext)\n'+A+'target_link_libraries(toy PUBLIC ext)\n',{'ext/ext.h':'\n','include/toy/toy.h':'#pragma once\n#include <ext.h>\nint toy();\n'})
q('e20',0,'',J+'set(CMAKE_CXX_STANDARD 17)\nset(CMAKE_CXX_EXTENSIONS OFF)\nset(CMAKE_POSITION_INDEPENDENT_CODE ON)\n'+A.replace('STATIC','SHARED'))
q('e21',0,'changes-consumer',J+'set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib CACHE INTERNAL "")\n'+A)
q('e22',0,'',J+A+'install(TARGETS toy)\ninstall(CODE "message(FATAL_ERROR never)")\ninclude(CPack)\n')

# Two versions, for --previous. v() writes one of them, w() the package with its
# answer. The older one is in a folder of its own.
V='include(GNUInstallDirs)\ninclude(CMakePackageConfigHelpers)\n'
A2='add_library(toy %s toy.cpp)\ntarget_include_directories(toy PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)\n'
X='install(TARGETS toy EXPORT toyTargets)\ninstall(DIRECTORY include/ DESTINATION include)\n'
def v(ver='1.2.0',body=A2%'STATIC',more={},cfg=C%'',rule='SameMajorVersion',inst=X,exp=E,after=''):
    return {**F,'CMakeLists.txt':f'cmake_minimum_required(VERSION 3.23)\nproject(toy VERSION {ver} LANGUAGES C CXX)\n'+V+body+inst+exp.replace('SameMajorVersion',rule)+after,'cfg.in':cfg,**more}
def w(n,code,kind,before,now,args=''):
    P[n]=(code,kind,f'--previous {folder}/{n}-before --previous-only {args}')
    for d,f in ((n,now),(n+'-before',before)):
        for k,t in f.items():
            if t is None: continue
            q=f'{folder}/{d}/{k}'; os.makedirs(os.path.dirname(q),exist_ok=True); open(q,'w').write(t)
O=v(); N='1.3.0'
IF='add_library(toy INTERFACE)\ntarget_include_directories(toy INTERFACE $<INSTALL_INTERFACE:include>)\n'
TH='include(CMakeFindDependencyMacro)\nfind_dependency(Threads)\n'
more=lambda *names,text='#pragma once\n':{f'include/toy/{x}':text for x in names}
w('f01',0,'',v(body=IF),v(N,body=IF,more=more('new.h')))
w('f02',0,'',O,v(N,body=A2%'SHARED'))
w('f03',0,'',v(more=more('old.h')),v(N,more={**more('new.h'),**more('old.h',text='#pragma once\n#include "new.h"\n')}))
w('f04',0,'',O,v(N,body=(A2%'STATIC').replace('INTERFACE:include>','INTERFACE:include/toy-1.3>'),inst=X.replace('DESTINATION include)','DESTINATION include/toy-1.3)')))
w('f05',0,'lost-header',v(body=(A2%'STATIC').replace('INTERFACE:include>','INTERFACE:include;include/toy>').replace(' $<INSTALL',' "$<INSTALL').replace('toy>)','toy>")')),v(N))
CORE='set_target_properties(toy PROPERTIES EXPORT_NAME core)\n'
w('f06',0,'',O,v(N,body=A2%'STATIC'+CORE,cfg=C%''+'add_library(toy::toy ALIAS toy::core)\n'))
w('f07',0,'',v(body='find_package(Threads REQUIRED)\n'+A2%'STATIC'+'target_link_libraries(toy PUBLIC Threads::Threads)\n',cfg=C%TH),v(N,body='find_package(Threads REQUIRED)\n'+A2%'STATIC'+'target_link_libraries(toy PRIVATE Threads::Threads)\n',cfg=C%TH))
API={'include/toy/toy.h':'#pragma once\nTOY_API int toy();\n'}
w('f08',1,'header-breaks',v(body=A2%'STATIC'+'target_compile_definitions(toy PUBLIC TOY_API=)\n',more=API),v(N,body=A2%'STATIC'+'target_compile_definitions(toy PRIVATE TOY_API=)\n',more=API))
CON={'include/toy/toy.h':'#pragma once\ntemplate<class T> concept Any = true;\nint toy();\n'}
w('f09',0,'newer-standard',O,v(N,body=A2%'STATIC'+'target_compile_features(toy PUBLIC cxx_std_20)\n',more=CON))
w('f10',1,'header-breaks',O,v(N,body=A2%'STATIC'+'set_target_properties(toy PROPERTIES CXX_STANDARD 20)\n',more=CON))
PARTS='@PACKAGE_INIT@\nforeach(c IN LISTS toy_FIND_COMPONENTS)\n  set(f "${CMAKE_CURRENT_LIST_DIR}/toy-${c}-targets.cmake")\n  if(EXISTS "${f}")\n    include("${f}")\n    set(toy_${c}_FOUND 1)\n  endif()\nendforeach()\ncheck_required_components(toy)\n'
def split(*names,rename={}):
    body='include_directories(include)\n'+''.join(f'add_library({x} STATIC toy.cpp)\ntarget_include_directories({x} INTERFACE $<INSTALL_INTERFACE:include>)\nset_target_properties({x} PROPERTIES EXPORT_NAME {rename.get(x,x)})\ninstall(TARGETS {x} EXPORT e{x})\ninstall(EXPORT e{x} NAMESPACE toy:: FILE toy-{x}-targets.cmake DESTINATION ${{CMAKE_INSTALL_LIBDIR}}/cmake/toy)\n' for x in names)
    return dict(body=body,inst=D,cfg=PARTS,exp=E.split('\n',1)[1])
w('f11',1,'lost-component',v(**split('core','net')),v(N,**split('core')))
w('f12',1,'lost-target',v(**split('core','net')),v(N,**split('core','net',rename={'net':'network'})))
w('f13',1,'lost-version',O,v(N,rule='SameMinorVersion'))
w('f14',0,'',v(body=IF),v(N))
FN='function(toy_add_plugin)\nendfunction()\n'
w('f15',0,'',v(cfg=C%''+FN),v(N,cfg=C%''+'include("${CMAKE_CURRENT_LIST_DIR}/toyMacros.cmake")\n',more={'toyMacros.cmake':FN},after='install(FILES toyMacros.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/toy)\n'))
w('f16',0,'lost-function',v(cfg=C%''+'macro(toy_internal_setup)\nendmacro()\n'),v(N))
w('f17',1,'lost-variable',v(cfg='@PACKAGE_INIT@\nset_and_check(TOY_INCLUDE_DIR "@PACKAGE_CMAKE_INSTALL_INCLUDEDIR@")\n'+(C%'').split('\n',1)[1],exp=E.replace('/cmake/toy)\nwrite','/cmake/toy PATH_VARS CMAKE_INSTALL_INCLUDEDIR)\nwrite')),v(N))
OLD='@PACKAGE_INIT@\nset(TOY_INCLUDE_DIRS "${PACKAGE_PREFIX_DIR}/include")\nset(TOY_LIBRARIES "${PACKAGE_PREFIX_DIR}/lib/libtoy.a")\n'
NOX=dict(inst='install(TARGETS toy DESTINATION lib)\n'+X.split('\n',1)[1],exp=E.split('\n',1)[1])
w('f18',0,'',v(cfg=OLD,**NOX),v(N,cfg=OLD+'include("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\n'))
w('f19',1,'lost-header',v(cfg=OLD,more=more('x.h'),**NOX),v(N,cfg=OLD,**NOX))
UTIL='file(WRITE ${PROJECT_BINARY_DIR}/u/toyutil-config.cmake "add_library(toy::util INTERFACE IMPORTED)\\n")\ninstall(DIRECTORY ${PROJECT_BINARY_DIR}/u/ DESTINATION lib/cmake/toyutil)\n'
w('f20',1,'lost-package',v(after=UTIL),v(N))
GEN={'gen.cpp':'int main(){}\n'}; GENB='add_executable(gen gen.cpp)\ninstall(TARGETS gen EXPORT toyTargets)\n'
w('f21',1,'lost-target',v(body=A2%'STATIC'+GENB,more=GEN),v(N))
w('f22',0,'',v(body=A2%'STATIC'+GENB,more=GEN),v(N,body=A2%'STATIC'+GENB,more=GEN))
PC=lambda n:f'file(WRITE ${{PROJECT_BINARY_DIR}}/{n} "Name: toy\\nDescription: toy\\nVersion: 1\\n")\ninstall(FILES ${{PROJECT_BINARY_DIR}}/{n} DESTINATION ${{CMAKE_INSTALL_LIBDIR}}/pkgconfig)\n'
w('f23',1,'lost-pc-file',v(after=PC('toy.pc')),v(N,after=PC('toy-1.pc')))
w('f24',0,'lost-package',O,v('2.0.0',exp=E.replace('toyConfig','toy2Config').replace('cmake/toy)','cmake/toy2)')))
w('f25',1,'lost-header',v(more=more('Core',text='#include "toy.h"\n')),v(N))
w('f26',0,'',v(more=more('experimental/x.h')),v(N))
w('f27',2,'dependency-not-here',O,v(N,cfg=C%'include(CMakeFindDependencyMacro)\nfind_dependency(NoSuchThing)\n'))
OPT='option(TOY_INSTALL "" OFF)\nif(NOT TOY_INSTALL)\n  return()\nendif()\n'
w('f28',0,'',v(body=A2%'STATIC'+OPT),v(N,body=A2%'STATIC'+OPT),'-- -DTOY_INSTALL=ON')
FS2='install(TARGETS toy EXPORT toyTargets FILE_SET HEADERS)\n'
w('f29',1,'lost-header',v(more=more('x.h')),v(N,more=more('x.h'),body='add_library(toy STATIC toy.cpp)\n'+FS,inst=FS2))
w('f30',0,'',O,v(N,more={'include/toy/toy.h':'#pragma once\nint toy2();\n','toy.cpp':'int toy2(){return 1;}\n'}))
w('f31',1,'target-breaks',O,v(N,body='find_package(Threads REQUIRED)\n'+A2%'STATIC'+'target_link_libraries(toy PUBLIC Threads::Threads)\n'))
w('f32',0,'',O,O)

S=A2%'STATIC'
w('g01',0,'',O,v(N),'-- -DCMAKE_BUILD_TYPE=Debug')
SO='set_target_properties(toy PROPERTIES SOVERSION %s VERSION %s.0)\n'
w('g02',0,'',v(body=A2%'SHARED'+SO%(1,1)),v(N,body=A2%'SHARED'+SO%(2,2)))
LOW=E.replace('toyConfig.cmake INSTALL','toy-config.cmake INSTALL').replace('toyConfigVersion','toy-config-version').replace('FILES ${PROJECT_BINARY_DIR}/toyConfig.cmake','FILES ${PROJECT_BINARY_DIR}/toy-config.cmake')
w('g03',0,'',v(exp=LOW),v(N))
GUARD=(C%'').replace('@PACKAGE_INIT@\n','@PACKAGE_INIT@\nif(TARGET toy::toy)\n  return()\nendif()\n')
w('g04',0,'',v(cfg=GUARD),v(N,cfg=GUARD))
NEED='if(NOT toy_FIND_COMPONENTS)\n  set(toy_FOUND 0)\n  set(toy_NOT_FOUND_MESSAGE "name a component")\n  return()\nendif()\n'
def need(names): return dict(split(*names),cfg=PARTS.replace('foreach(c',NEED+'foreach(c',1))
w('g05',1,'lost-component',v(**need(['core','net'])),v(N,**need(['core'])))
def stops(names): return dict(split(*names),cfg=PARTS.replace('endif()\nendforeach','else()\n    message(FATAL_ERROR "no component ${c}")\n  endif()\nendforeach').replace('  endif()\n  else()','  else()'))
w('g06',1,'lost-component',v(**stops(['core','net'])),v(N,**stops(['core'])))
w('g07',1,'lost-header',v(more=more('x.hpp')),v(N,more=more('x.h')))
GH='file(WRITE ${PROJECT_BINARY_DIR}/gen/toy/version.h "#define TOY 1\\n")\ninstall(DIRECTORY ${PROJECT_BINARY_DIR}/gen/ DESTINATION include)\n'
w('g08',1,'lost-header',v(after=GH),v(N))
TWO='add_library(a STATIC toy.cpp)\nadd_library(b STATIC toy.cpp)\ninclude_directories(a b include)\ntarget_include_directories(a INTERFACE $<INSTALL_INTERFACE:include/a>)\ntarget_include_directories(b INTERFACE $<INSTALL_INTERFACE:include/b>)\n'
TI='install(TARGETS a b EXPORT toyTargets)\ninstall(DIRECTORY a b DESTINATION include)\n'
ONE='#pragma once\n'
w('g09',1,'lost-header',v(body=TWO,inst=TI,more={'a/x.h':ONE,'a/a.h':ONE,'b/b.h':ONE}),v(N,body=TWO,inst=TI,more={'b/x.h':ONE,'a/a.h':ONE,'b/b.h':ONE}))
w('g10',0,'',v(body=TWO,inst=TI,more={'a/x.h':ONE,'a/a.h':ONE,'b/b.h':ONE}),v(N,body=TWO+'target_link_libraries(a PUBLIC b)\n',inst=TI,more={'b/x.h':ONE,'a/a.h':ONE,'b/b.h':ONE}))
w('g11',1,'target-breaks',O,v(N,body='find_package(Threads REQUIRED)\n'+S+'target_link_libraries(toy PRIVATE Threads::Threads)\n'))
w('g12',1,'lost-target',v('2026.1.0'),v('2026.2.0',body=S+CORE))
w('g13',1,'lost-target',v('0.3.1'),v('0.3.2',body=S+CORE))
w('g14',0,'',v(rule='AnyNewerVersion'),v('2.0.0',rule='AnyNewerVersion'))
NOV=E.replace('write_basic_package_version_file(${PROJECT_BINARY_DIR}/toyConfigVersion.cmake COMPATIBILITY SameMajorVersion)\n','').replace(' ${PROJECT_BINARY_DIR}/toyConfigVersion.cmake','')
w('g15',0,'new-major-version',v(exp=NOV),v('2.0.0',body=S+CORE,exp=NOV))
w('g16',1,'lost-version',v('2.0.0'),v('1.9.0'))
w('g17',1,'lost-target',v(body=S+'add_library(headers INTERFACE)\ntarget_include_directories(headers INTERFACE $<INSTALL_INTERFACE:include>)\ninstall(TARGETS headers EXPORT toyTargets)\n'),v(N))
w('g18',0,'',v(cfg=C%''+'macro(toy_add)\nendmacro()\n'),v(N,cfg=C%''+'function(TOY_ADD)\nendfunction()\n'))
w('g19',1,'header-breaks',v(more=more('x.h')),v(N,more=more('x.h',text='#error x.h is gone, include toy.h\n')))
CL=lambda f:{k:t.replace('LANGUAGES C CXX','LANGUAGES C').replace('toy.cpp','toy.c') if k=='CMakeLists.txt' else t for k,t in {**f,'toy.c':'int toy(void){return 1;}\n','toy.cpp':None,'include/toy/toy.h':'#pragma once\nint toy(void);\n'}.items()}
w('g20',0,'',CL(v()),CL(v(N)))
LAX='@PACKAGE_INIT@\ninclude_guard(GLOBAL)\nmessage(STATUS "toy ${toy_FIND_COMPONENTS}")\n'+(C%'').split('\n',1)[1].replace('check_required_components(toy)\n','')
w('g21',0,'',v(cfg=LAX),v(N,cfg=LAX))
LN='install(CODE "file(CREATE_LINK toy.h \\"\\${CMAKE_INSTALL_PREFIX}/include/toy/t.h\\" SYMBOLIC)")\n'
w('g22',0,'',v(after=LN),v(N,after=LN))
w('g23',0,'',v(after=UTIL),v(N,after=UTIL.replace('lib/cmake/toyutil','share/cmake/toyutil')))
w('g24',1,'lost-header',v(more=more('Part.h')),v(N,more=more('part.h')))
w('g25',0,'',O,v(N,exp=E.replace('${CMAKE_INSTALL_LIBDIR}/cmake/toy','share/toy/cmake')))

wrong=0
only=sys.argv[3] if len(sys.argv)>3 else ''
for n,(code,kind,args) in P.items():
    if not n.startswith(only): continue
    r=subprocess.run([tool,'check',f'{folder}/{n}','--quiet']+args.split(),capture_output=True,text=True)
    good=r.returncode==code and (not kind or f'[{kind}]' in r.stdout) and (code or kind or '\nNotes' not in r.stdout)
    if not good:
        wrong+=1
        print('DIFFERENT:',n,'expected',code,kind,'and got',r.returncode,'\n'+(r.stdout+r.stderr)[:900])
print(sum(n.startswith(only) for n in P)-wrong,'as expected,',wrong,'not')
sys.exit(wrong>0)
