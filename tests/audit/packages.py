#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Small packages with an expected answer: python3 packages.py FOLDER RSCONSUMER

p(name, exit code, name of a finding or note, ...) writes a package to FOLDER.
The answers were written down before the first run. Needs Linux with GCC 13.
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

wrong=0
for n,(code,kind,args) in P.items():
    r=subprocess.run([tool,'check',f'{folder}/{n}','--quiet']+args.split(),capture_output=True,text=True)
    good=r.returncode==code and (not kind or f'[{kind}]' in r.stdout) and (code or kind or '\nNotes' not in r.stdout)
    if not good:
        wrong+=1
        print('DIFFERENT:',n,'expected',code,kind,'and got',r.returncode,'\n'+(r.stdout+r.stderr)[:900])
print(len(P)-wrong,'as expected,',wrong,'not')
sys.exit(wrong>0)
