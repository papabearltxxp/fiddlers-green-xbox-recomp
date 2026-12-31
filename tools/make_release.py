"""make_release.py <version> [llvm-mingw zip]: puts the download together. GitHub runs this for every version; it works the same on a PC.
It adds what is not in this repository: the free compiler (from its makers, checked) and the start program, compiled from start/start.c."""
import hashlib, os, shutil, subprocess, sys, urllib.request, zipfile
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); V = sys.argv[1]; OUT = os.path.join(R, 'release'); TOP = os.path.join(OUT, 'Land of the Dead PC')
src = open(os.path.join(R, 'builder', 'build.py'), encoding='utf-8').read(); val = {}
for l in src.splitlines():                                             # the same compiler the builder itself names
    if l.startswith(('CC_NAME', 'CC_URL', 'CC_SHA')): exec(l, val)
shutil.rmtree(OUT, ignore_errors=True); os.makedirs(TOP)
z = sys.argv[2] if len(sys.argv) > 2 else os.path.join(OUT, 'compiler.zip')
if len(sys.argv) < 3: urllib.request.urlretrieve(val['CC_URL'], z)
if hashlib.sha256(open(z, 'rb').read()).hexdigest() != val['CC_SHA']: sys.exit('the compiler is not the expected file')
shutil.copytree(os.path.join(R, 'builder'), os.path.join(TOP, 'builder'), ignore=shutil.ignore_patterns('compiler', 'work', 'sharp.exe', '__pycache__', 'nvngx_dlss.dll'))
for f in ('recomplauncher.json', 'Read me first.txt', 'Make the textures sharper.bat', 'LICENSE'): shutil.copy2(os.path.join(R, f), TOP)

BIN = 'x86_64-w64-mingw32-clang.exe clang-23.exe ld.lld.exe libLLVM-23.dll libclang-cpp.dll libc++.dll libunwind.dll libwinpthread-1.dll'.split()
def want(p):                                                           # only what a 64-bit Windows program in C needs
    if p == 'LICENSE.TXT' or p.startswith('x86_64-w64-mingw32/share/'): return True
    if p.startswith('bin/'): return p[4:] in BIN or p.endswith('.cfg') and ('x86_64' in p or 'common' in p)
    if p.startswith('lib/clang/'): return '/include/' in p or p.endswith('libclang_rt.builtins-x86_64.a')
    if p.startswith('include/'): return p.endswith(('.h', '.inl')) and not p.startswith(('include/c++/', 'include/ddk/'))
    return p.startswith('x86_64-w64-mingw32/lib/') and not p.endswith(('libc++.a', 'libc++experimental.a'))
C = os.path.join(TOP, 'builder', 'compiler'); os.makedirs(C)
with zipfile.ZipFile(z) as q:
    for i in q.infolist():
        p = i.filename.partition('/')[2]
        if p and not i.is_dir() and want(p): q.extract(i, C)
open(os.path.join(C, 'ok'), 'w').close(); cc = os.path.join(C, val['CC_NAME'], 'bin', BIN[0])
subprocess.run([cc, '-O2', '-Wall', '-static', '-mwindows', '-municode', '-s', os.path.join(R, 'start', 'start.c'), '-o', os.path.join(TOP, 'Land of the Dead.exe'), '-lshell32', '-luser32'], check=True)
name = os.path.join(OUT, 'Land-of-the-Dead-%s-Windows-x64.zip' % V); n = 0
with zipfile.ZipFile(name, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as q:
    for d, _, F in os.walk(TOP):
        for f in F: p = os.path.join(d, f); q.write(p, os.path.relpath(p, OUT)); n += 1
print('%s: %d files, %.0f MB' % (os.path.basename(name), n, os.path.getsize(name) / 1e6))
