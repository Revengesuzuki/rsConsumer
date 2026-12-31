#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks packages with strange content: python3 strange.py FOLDER RSCONSUMER

Writes them to FOLDER, which has to be new, and compares the exit codes. Needs
Linux, 7 GB on the disk and an account that is not root. Run it with little
memory to see if something reads without limit. Not a part of ctest, because it
takes minutes.
"""
import os, random, socket, subprocess, sys, time

folder, tool = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
os.makedirs(folder)
os.chdir(folder)
T={'CMakeLists.txt':'''cmake_minimum_required(VERSION 3.20)
project(toy VERSION 1.0 LANGUAGES CXX)
add_library(toy STATIC toy.cpp)
target_include_directories(toy PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
install(TARGETS toy EXPORT toyTargets)
install(DIRECTORY include/ DESTINATION include)
install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)
install(FILES toyConfig.cmake DESTINATION lib/cmake/toy)
''','toyConfig.cmake':'include("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\n','toy.cpp':'int toy(){return 1;}\n','include/toy/toy.h':'#pragma once\nint toy();\n'}
def mk(n,more={},cm=''):
    for k,v in {**T,**more}.items():
        p=n+'/'+k; os.makedirs(os.path.dirname(p),exist_ok=True)
        if k=='CMakeLists.txt': v+=cm
        open(p,'wb' if isinstance(v,bytes) else 'w').write(v)
R=random.Random(1)
mk('fifo'); os.mkfifo('fifo/pipe')
mk('sock'); os.makedirs('sock/.git'); os.chdir('sock/.git'); s=socket.socket(socket.AF_UNIX); s.bind('fsmonitor.ipc'); os.chdir('../..')
mk('linkloop'); os.symlink('.','linkloop/loop'); os.symlink('/','linkloop/root'); os.symlink('nothing','linkloop/include/toy/dangling.h')
mk('hdrloop',{'include/toy/a.h':'#include "b.h"\n','include/toy/b.h':'#include "a.h"\n'})
mk('unreadable'); os.chmod('unreadable/toy.cpp',0)
mk('binheader',{'include/toy/x.h':R.randbytes(300000)})
mk('nulls',{'include/toy/x.h':b'\0'*1000000+b'\n#include "gone.h"\n'})
mk('longline',{'include/toy/x.h':'#include "'+'a'*5000000+'.h"\n'})
mk('manyinc',{'include/toy/x.h':''.join('#include "g%d.h"\n'%i for i in range(20000))})
mk('deepif',{'include/toy/x.h':'#if 1\n'*50000+'#endif\n'*50000})
mk('deepparen',{'lib.cmake':'set(a '+'('*200000+')'*200000+')\n','lib2.cmake':'set(a "'+'${'*200000},'install(FILES lib.cmake lib2.cmake DESTINATION lib/cmake/toy)\n')
mk('bracket',{'lib.cmake':'set(a ['+'='*2000000+'[\n'},'install(FILES lib.cmake DESTINATION lib/cmake/toy)\n')
mk('bincmake',{'lib.cmake':R.randbytes(2000000)},'install(FILES lib.cmake DESTINATION lib/cmake/toy)\n')
mk('sparse',{},'install(FILES big.so big.h big.cmake DESTINATION share)\n')
for e in('so','h','cmake'):
    with open('sparse/big.'+e,'wb') as f:
        if e=='so': f.write(b'\x7fELF\x02\x01\x01'+b'\0'*9+b'\x03\0')
        f.truncate(3<<30)
mk('noise',{},'execute_process(COMMAND sh -c "yes 0123456789abcdef | head -c 3000000000")\n')
mk('manyfiles',{f'include/toy/d{i//100}/h{i}.h':'#pragma once\n#include <vector>\n' for i in range(20000)})
mk('emptyconfig',{'toyConfig.cmake':''})
os.makedirs('empty'); os.makedirs('emptycm'); open('emptycm/CMakeLists.txt','w').close()
os.makedirs('bincm'); open('bincm/CMakeLists.txt','wb').write(R.randbytes(100000))
mk('names',{'include/toy/x.h':'#include "gone\tx\\"y.h"\n#include "part\x01.h"\n','src/part\x01.h':'\n'})
open(b'names/include/toy/bad\xff\xfe\n.h','w').write('#include "gone2.h"\n'); os.makedirs('names/src',exist_ok=True); open('names/src/gone2.h','w').write('\n')
mk('ctrl',{'toyConfig.cmake':'message(FATAL_ERROR "a \\"quote\\" \x01\x1b[31m red\\n::error::x \\\\ end")\n'})
mk('semis',{},'add_library("we-ird.x+y" INTERFACE)\ninstall(TARGETS "we-ird.x+y" EXPORT toyTargets)\n')
mk('selfinc',{'toyConfig.cmake':'include("${CMAKE_CURRENT_LIST_FILE}")\n'})
mk('killpar',{},'execute_process(COMMAND sh -c "kill -9 $PPID")\n')
mk('rmtree',{},'install(CODE "file(REMOVE_RECURSE \\"${CMAKE_BINARY_DIR}\\" \\"${CMAKE_SOURCE_DIR}\\")")\n')
mk('hugecfg',{'toyConfig.cmake':'include("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\n'+'set(A 1)\n'*300000})
mk('laughs',{},'install(CODE [[if(0)\nset(a xxxxxxxxxxxxxxxx)\n'+'set(a "${a}${a}")\n'*60+'endif()]])\n')

other={'unreadable':2,'emptyconfig':1,'empty':2,'emptycm':2,'bincm':2,'ctrl':1,'selfinc':1,'killpar':2}
wrong=0
for d in sorted(os.listdir('.')):
    start=time.time()
    r=subprocess.run([tool,'check',d,'--quiet'],capture_output=True)
    want=other.get(d,0)
    wrong+=r.returncode!=want
    print(f"{d}: {r.returncode}{'' if r.returncode==want else ', expected '+str(want)} after {time.time()-start:.0f} s")
sys.exit(wrong>0)
