#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares what is on the disk before and after: python3 harmless.py FOLDER RSCONSUMER [PROJECT...]

Writes projects to FOLDER, which has to be new, with a home folder and a folder
for temporary files. After every run, also after one that was stopped halfway,
all of it has to be the same as before, and no process may be left. Needs Git,
and on Linux an account that is not root. With names, only those projects are
tried. Not a part of ctest, because it takes minutes.
"""
import hashlib, os, signal, stat, subprocess, sys, time

windows = os.name == 'nt'
folder, tool, only = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3:]
home, temp, projects, outside = (os.path.join(folder, x) for x in ('home', 'temp', 'projects', 'outside'))
for d in (home, temp, projects, outside, os.path.join(home, '.cmake', 'packages', 'other')):
    os.makedirs(d)

def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        f.write(text)

write(os.path.join(home, '.cmake', 'packages', 'other', 'abc'), '/some/where')
write(os.path.join(home, '.profile'), 'x\n')
write(os.path.join(outside, 'f.txt'), 'keep\n')
env = {**os.environ, 'TMPDIR': temp, 'TMP': temp, 'TEMP': temp}
env.update({'USERPROFILE': home} if windows else {'HOME': home})
git_env = {**{k: v for k, v in env.items() if not k.startswith('GIT_')}, 'GIT_CONFIG_NOSYSTEM': '1', 'GIT_CONFIG_GLOBAL': os.devnull}

CMAKE = '''cmake_minimum_required(VERSION 3.20)
project(toy VERSION %s LANGUAGES CXX)
add_library(toy STATIC toy.cpp)
add_library(toy::toy ALIAS toy)
target_include_directories(toy PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
install(TARGETS toy EXPORT toyTargets)
install(DIRECTORY include/ DESTINATION include)
install(EXPORT toyTargets NAMESPACE toy:: DESTINATION lib/cmake/toy)
install(FILES toyConfig.cmake DESTINATION lib/cmake/toy)
configure_file(toy.pc.in toy.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/toy.pc DESTINATION lib/pkgconfig)
'''
PC = 'prefix=@CMAKE_INSTALL_PREFIX@\nName: toy\nDescription: toy\nVersion: 1\nCflags: -I${prefix}/include\nLibs: -L${prefix}/lib -ltoy\n'

def make(name, more='', source='int toy() { return 1; }\n'):
    """The project, and a second one with the previous version and one more header."""
    for version, path in (('1.1', os.path.join(projects, name)), ('1.0', os.path.join(projects, name + '-before'))):
        files = {'CMakeLists.txt': CMAKE % version + more, 'toyConfig.cmake': 'include("${CMAKE_CURRENT_LIST_DIR}/toyTargets.cmake")\n',
                 'toy.pc.in': PC, 'toy.cpp': source, 'include/toy/toy.h': '#pragma once\n#include <vector>\nint toy();\n', '.gitignore': 'build\n'}
        if version == '1.0':
            files['include/toy/old.h'] = '#pragma once\n'
        for file, text in files.items():
            write(os.path.join(path, file), text)
        for args in (['init', '-q'], ['add', '.'], ['-c', 'user.name=a', '-c', 'user.email=a@a', '-c', 'commit.gpgsign=false', 'commit', '-q', '-m', 'x']):
            subprocess.run(['git', '-C', path, *args], env=git_env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        write(os.path.join(path, 'local.txt'), 'not in git\n')
    return os.path.join(projects, name)

# Visual Studio's own programs keep a cache there, for example dyntelconfig.json,
# in every build that uses them. With MinGW nothing is written there.
not_ours = os.path.join(home, 'AppData', 'Local', 'Microsoft') if windows else None
if windows:  # every home folder has these
    os.makedirs(not_ours)
    os.makedirs(os.path.join(home, 'AppData', 'Roaming'))

def snapshot():
    all_ = {}
    for top in (home, temp, projects, outside):
        for root, dirs, files in os.walk(top):
            for name in dirs + files:
                path = os.path.join(root, name)
                if not_ours and ((path + os.sep).startswith(not_ours + os.sep) or not_ours.startswith(path + os.sep)):
                    continue
                s = os.lstat(path)
                if stat.S_ISLNK(s.st_mode):
                    all_[path] = (s.st_mode, os.readlink(path))
                elif stat.S_ISREG(s.st_mode):
                    with open(path, 'rb') as f:
                        all_[path] = (s.st_mode, s.st_mtime_ns, hashlib.sha1(f.read()).hexdigest())
                else:
                    all_[path] = (s.st_mode,)
    return all_

def processes():
    """Those that have our folder for temporary files in their command."""
    if windows:
        out = subprocess.run(['powershell', '-NoProfile', '-Command', 'Get-CimInstance Win32_Process | ForEach-Object { $_.CommandLine }'], capture_output=True, text=True).stdout
        return [l for l in out.splitlines() if temp.lower() in l.lower().replace('/', '\\')]
    return subprocess.run(['pgrep', '-u', str(os.getuid()), '-f', temp], capture_output=True, text=True).stdout.split()

make('healthy')
make('does_not_build', source='int toy( {\n')
make('writes', 'file(WRITE ${CMAKE_SOURCE_DIR}/made.txt x)\nfile(REMOVE ${CMAKE_SOURCE_DIR}/local.txt)\nfile(REMOVE_RECURSE ${CMAKE_SOURCE_DIR}/.git)\n')
if not windows:  # there it is in the registry of the system, which snapshot() does not see
    make('registry', 'set(CMAKE_EXPORT_PACKAGE_REGISTRY ON)\nset(CMAKE_EXPORT_NO_PACKAGE_REGISTRY OFF CACHE BOOL "" FORCE)\ncmake_policy(SET CMP0090 OLD)\n'
         'export(TARGETS toy FILE t.cmake)\nexport(PACKAGE toy)\n')
make('odd_flags', 'file(APPEND ${CMAKE_CURRENT_BINARY_DIR}/toy.pc "Libs.private: -Wl,-Map=${CMAKE_SOURCE_DIR}/map.txt -o ${CMAKE_SOURCE_DIR}/out.txt -L${CMAKE_SOURCE_DIR}\\n")\n')
make('top_folder', 'file(READ ${CMAKE_SOURCE_DIR}/toy.cpp text)\n')
wait = 'COMMAND ${CMAKE_COMMAND} -E sleep 2'
make('slow', f'execute_process({wait})\nadd_custom_target(s ALL {wait})\nadd_dependencies(toy s)\n')
links = make('links')
if windows:
    subprocess.run(['cmd', '/c', 'mklink', '/J', os.path.join(links, 'include', 'away'), outside], check=True, stdout=subprocess.DEVNULL)
else:
    os.symlink(outside, os.path.join(links, 'include', 'away'))
    os.symlink(os.path.join(outside, 'f.txt'), os.path.join(links, 'f'))
    os.symlink('../..', os.path.join(links, 'up'))
    # A full path into the source, which the build writes through, and a rule that installs through a link.
    full = make('full_link', 'file(WRITE ${CMAKE_SOURCE_DIR}/full/made.txt x)\n')
    for path in (full, full + '-before'):
        os.symlink(os.path.join(path, 'include'), os.path.join(path, 'full'))
    tree = os.path.join(make('install_through', 'install(DIRECTORY tree/ DESTINATION share)\ninstall(FILES toy.cpp DESTINATION share/away)\n'), 'tree')
    os.makedirs(tree)
    os.symlink(outside, os.path.join(tree, 'away'))
for path in (make('read_only'), os.path.join(projects, 'read_only-before')):
    for root, dirs, files in os.walk(path):
        for f in files:
            os.chmod(os.path.join(root, f), 0o444)
        if not windows:
            os.chmod(root, 0o555)

bad = runs = 0

def run(name, options, stop=None, after=0.0):
    global bad, runs
    if only and name not in only:
        return
    runs += 1
    path = os.path.join(projects, name)
    options = [path + '-before' if o == '@' else o for o in options]
    before = snapshot()
    extra = {'creationflags': subprocess.CREATE_NEW_PROCESS_GROUP} if windows else {'start_new_session': True}
    p = subprocess.Popen([tool, 'check', path, '--quiet', *options], env=env, cwd=outside, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **extra)
    if stop:
        time.sleep(after)
        p.send_signal(stop)
    output = p.communicate()[0]
    now = snapshot()
    changed = sorted(k for k in set(before) | set(now) if before.get(k) != now.get(k))
    left = processes()
    # A stopped run ends with 130, or it was done before.
    wrong = bool(changed or left or p.returncode not in ((130, 0, 1) if stop else (0, 1, 2)))
    bad += wrong
    print('DIFFERENT' if wrong else 'the same ', name, ' '.join('@' if o.startswith(path) else o for o in options), f'stopped after {after} s' if stop else '',
          'exit', p.returncode, changed[:5], left[:3], flush=True)
    if wrong:
        print(output.decode(errors='replace')[-1500:])

for name in sorted(os.listdir(projects)):
    if not name.endswith('-before') and name != 'slow':
        run(name, ['--pkg-config', '--previous', '@', '--subproject'])
run('healthy', ['--previous-only', '--previous', '@'])
run('healthy', ['--subproject-only'])
run('healthy', ['--pkg-config-only'])
run('odd_flags', ['--pkg-config-only'])
run('healthy', ['--shared-and-static', '--previous', '@'])
for stop in ([signal.CTRL_BREAK_EVENT] if windows else [signal.SIGINT, signal.SIGTERM, signal.SIGHUP]):
    for after in (0.3, 1.5, 3.5, 6, 9, 12):
        run('slow', ['--pkg-config-only', '--previous', '@'], stop, after)
print(runs - bad, 'runs left everything as it was,', bad, 'did not')
sys.exit(bad > 0 or runs == 0)
