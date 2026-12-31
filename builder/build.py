"""Land of the Dead: Road to Fiddler's Green (Xbox, 2005) - PC builder.
Makes the PC game out of your own disc image. The download itself contains nothing of the game."""
import os, sys, re, struct, hashlib, shutil, subprocess, time, zipfile, ctypes, threading, traceback, inspect
import urllib.request
from concurrent.futures import ThreadPoolExecutor, as_completed

HERE = os.path.dirname(os.path.abspath(__file__)); TOP = os.path.dirname(HERE)
DATA = os.environ.get('RECOMPLAUNCHER_DATA') or TOP; CACHE = os.path.join(DATA, 'cache') if DATA != TOP else HERE   # a launcher names the folder for everything that is made
OUT = os.path.join(DATA, 'Land of the Dead'); WORK = os.path.join(CACHE, 'work'); LOG = os.path.join(DATA, 'builder log.txt'); BUILT = os.path.join(OUT, 'built.txt'); WHOLE = os.path.join(OUT, 'unpacked.txt')
QUIET = '--prepare' in sys.argv; os.makedirs(CACHE, exist_ok=True)                 # --prepare: started by a launcher, no window, no questions
XBE = '1afae324be1db1f7ca121abef06d47b8eb9ade958a1b6d5dcf379a5012f3a82b'          # Default.xbe of the version this port was made for
CC_NAME = 'llvm-mingw-20261215-ucrt-x86_64'; CC_SIZE = 190743735
CC_URL = 'https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/' + CC_NAME + '.zip'
CC_SHA = '3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797'
DL_URL = 'https://raw.githubusercontent.com/NVIDIA/DLSS/9981c6350dc58c0ce21f024fd65e31e851c31689/lib/Windows_x86_64/rel/nvngx_dlss.dll'; DL_SIZE = 58956912
DL_SHA = 'd00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e'
LOW = 0x4000                                                                       # below-normal priority: the PC stays usable
os.system(''); G, Y, R, D, B, N = '\x1b[92m', '\x1b[93m', '\x1b[91m', '\x1b[90m', '\x1b[1m', '\x1b[0m'
log = open(LOG, 'w', encoding='utf-8', errors='replace')

class Stop(Exception): pass
def note(t): log.write(t.rstrip() + '\n'); log.flush()
def say(t=''):
    note(re.sub('\x1b\\[\\d+m', '', t))
    if not QUIET: print(t, flush=True)
STEPS = 5; step_t = 0; part = (0, 0); told = (-1, '', 0); title = ''; game_part = 1.0
PARTS = {3: (.02, .08), 4: (.08, .62), 5: (.62, .99)}                               # how much of the whole each step takes
def tell(v, t):
    global told
    if v - told[0] >= .002 and time.time() - told[2] > .3 or t != told[1] and time.time() - told[2] > 1 or told[0] < 0: print('progress %.3f %s' % (v, t), flush=True); told = (v, t, time.time())
def step(n, t):
    global step_t, part, title
    step_t = time.time(); title = t
    if QUIET:
        part = (game_part, .999) if n == 6 else tuple(x * game_part for x in PARTS.get(n, (.01, .01))); note('\n[%d/%d] %s' % (n, STEPS, t))
        if n > 2: tell(part[0], t)
        return
    print('\n%s[%d/%d]%s %s%s%s' % (G, n, STEPS, N, B, t, N), flush=True); note('\n[%d/%d] %s' % (n, STEPS, t))
def bar(done, total, what=''):
    if QUIET: tell(part[0] + (part[1] - part[0]) * min(done / max(total, 1), 1), title + (what[what.index(', about'):] if ', about' in what else '')); return
    w = 34; f = int(w * done / max(total, 1)); print('\r      %s%s%s%s %3d %%  %-34s' % (G, '#' * f, N, '.' * (w - f), 100 * done // max(total, 1), what[:34]), end='', flush=True)
def done():
    s = int(time.time() - step_t)
    if not QUIET: print('\r      %sdone%s%-70s' % (G, N, '  (%d:%02d)' % (s // 60, s % 60)), flush=True)
    note('done, %d s' % s)

# ---- 1: the disc -----------------------------------------------------------
def pick():
    """The file dropped on the start file, an image lying beside it, or a file window."""
    a = [x for x in sys.argv[1:] if x.strip() and not x.startswith('--')]
    if a: return os.path.abspath(a[0].strip('"'))
    f = [x for x in os.listdir(TOP) if x.lower().endswith('.iso')]
    if len(f) == 1: return os.path.join(TOP, f[0])
    say('Please choose your disc image (.iso) in the window that opens now.')
    class OFN(ctypes.Structure):
        _fields_ = [(n, t) for n, t in (('size', ctypes.c_uint), ('owner', ctypes.c_void_p), ('inst', ctypes.c_void_p), ('filter', ctypes.c_wchar_p), ('cf', ctypes.c_void_p), ('ncf', ctypes.c_uint), ('fi', ctypes.c_uint),
            ('file', ctypes.c_void_p), ('nfile', ctypes.c_uint), ('ft', ctypes.c_void_p), ('nft', ctypes.c_uint), ('dir', ctypes.c_wchar_p), ('title', ctypes.c_wchar_p), ('flags', ctypes.c_uint), ('fo', ctypes.c_ushort), ('fe', ctypes.c_ushort),
            ('ext', ctypes.c_wchar_p), ('cd', ctypes.c_void_p), ('hook', ctypes.c_void_p), ('tn', ctypes.c_wchar_p), ('pv', ctypes.c_void_p), ('res', ctypes.c_uint), ('fx', ctypes.c_uint))]
    b = ctypes.create_unicode_buffer(4096); o = OFN(); o.size = ctypes.sizeof(o); o.filter = 'Xbox disc image (*.iso)\0*.iso\0All files\0*.*\0'; o.file = ctypes.cast(b, ctypes.c_void_p); o.nfile = 4096; o.title = 'Your Land of the Dead disc image'; o.flags = 0x1000 | 0x800 | 0x8 | 0x4
    if not ctypes.windll.comdlg32.GetOpenFileNameW(ctypes.byref(o)): raise Stop('No file chosen.')
    return b.value

SEC = 2048
class Wrong(Stop): pass                                                              # not the copy that is needed
class Folder:
    """A copy that is already unpacked: the folder with default.xbe in it."""
    def __init__(s, path): s.top = path; s.files = [(os.path.relpath(os.path.join(d, f), path), os.path.join(d, f), os.path.getsize(os.path.join(d, f))) for d, _, F in os.walk(path) for f in F]
    def read(s, p, n, at=0):
        with open(p, 'rb') as f: f.seek(at); b = f.read(n)
        if len(b) != n: raise Stop('A file of the game could not be read: ' + p)
        return b
class Disc:
    def __init__(s, path):
        s.f = open(path, 'rb'); s.base = None
        for o in (0, 0x18300000, 0x2080000, 0xFD90000):                             # a plain game image, or a full disc with the video part in front
            s.f.seek(o + 0x10000)
            if s.f.read(20) == b'MICROSOFT*XBOX*MEDIA': s.base = o; s.root = struct.unpack('<II', s.f.read(8)); break
        if s.base is None: raise Wrong('This is not an image of an Xbox disc:\n      ' + path)
        s.files = []; s.walk(*s.root, '')
    def walk(s, sec, ln, path):
        if not ln or ln > 1 << 24: return
        s.f.seek(s.base + sec * SEC); d = s.f.read(ln); seen = set(); st = [0]
        while st:
            o = st.pop()
            if o in seen or o + 14 > len(d): continue
            seen.add(o); l, r, a, n, at, nl = struct.unpack('<HHIIBB', d[o:o + 14])
            if l == 0xFFFF: continue
            name = d[o + 14:o + 14 + nl].decode('latin1')
            if not name or name in ('.', '..') or set(name) & set('/\\:*?"<>|'): raise Stop('The image is damaged (odd file name).')
            if l: st.append(l * 4)
            if r: st.append(r * 4)
            if at & 0x10: s.walk(a, n, path + name + '\\')
            else: s.files.append((path + name, a, n))
    def read(s, sec, n, at=0):
        s.f.seek(s.base + sec * SEC + at); b = s.f.read(n)
        if len(b) != n: raise Stop('The image ends too early: it is not complete.')
        return b

def unpack(disc, xbe):
    skip = ('default.xbe', 'dashupdate.xbe', 'update.xbe'); L = [f for f in disc.files if f[0].lower() not in skip]; total = sum(f[2] for f in L) or 1; got = 0; g = os.path.join(OUT, 'game'); os.makedirs(g, exist_ok=True)
    if os.path.exists(WHOLE): os.remove(WHOLE)
    for name, sec, n in L:
        p = os.path.join(g, name); os.makedirs(os.path.dirname(p), exist_ok=True)
        if not (os.path.exists(p) and os.path.getsize(p) == n):
            with open(p + '.part', 'wb') as f:
                q = 0
                while q < n: k = min(n - q, 1 << 22); s_ = disc.read(sec, k, q); f.write(s_); q += k; bar(got + q, total, os.path.basename(name))
            os.replace(p + '.part', p)
        got += n; bar(got, total, os.path.basename(name))
    open(os.path.join(g, 'Default.xbe'), 'wb').write(xbe)
    for ini in ('Default.ini', 'dotz.ini'):                                        # the engine's own switches for full detail
        p = os.path.join(g, 'System', ini); s = open(p, 'rb').read(); a = s
        for k, v in ((b'DetailTextures', b'True'), (b'HighDetailActors', b'True'), (b'SuperHighDetailActors', b'True'), (b'UseTrilinear', b'True'), (b'LevelOfAnisotropy', b'16')):
            i = s.find(b'[D3DDrv.D3DRenderDevice]'); j = s.find(b'\n' + k + b'=', i) if i >= 0 else -1
            if j >= 0: j += len(k) + 2; e = min(x for x in (s.find(b'\r', j), s.find(b'\n', j), len(s)) if x >= 0); s = s[:j] + v + s[e:]
        if s != a: open(p, 'wb').write(s)
    open(WHOLE, 'w').write(XBE)

# ---- downloads: only after a yes, only the one file that is meant ----------------
def ask(q):
    while 1:
        a = input(q).strip().lower(); note(q.strip() + ' ' + a)
        if a in ('y', 'yes', 'j', 'ja'): return True
        if a in ('n', 'no', 'nein'): return False
def same(p, size, sha):
    if not (os.path.exists(p) and os.path.getsize(p) == size): return False
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        while b := f.read(1 << 22): h.update(b)
    return h.hexdigest() == sha
def fetch(url, p, size, sha):
    try:
        with urllib.request.urlopen(url, timeout=60) as r, open(p + '.part', 'wb') as f:
            n = 0
            while b := r.read(1 << 18): f.write(b); n += len(b); bar(n, size, '%d of %d MB' % (n / 1e6, size / 1e6))
    except OSError as e: raise Stop('The download did not work (%s). Check the connection and start again.' % e)
    os.replace(p + '.part', p); print()
    if not same(p, size, sha): os.remove(p); raise Stop('The downloaded file is not the expected one, so it is not used. Please start again.')

# ---- DLSS: NVIDIA's own file, from NVIDIA -----------------------------------------
def dlss():
    p = os.path.join(CACHE, 'nvngx_dlss.dll')
    if QUIET or '--quiet' in sys.argv or same(p, DL_SIZE, DL_SHA): return
    say('\n      %sDo you have an NVIDIA RTX card?%s Then the game can use DLSS and DLAA, the best picture. For that it needs\n      one file from NVIDIA, under NVIDIA\'s licence (github.com/NVIDIA/DLSS, LICENSE.txt):' % (B, N))
    say('        file    nvngx_dlss.dll'); say('        from    github.com/NVIDIA/DLSS'); say('        size    %d MB' % round(DL_SIZE / 1e6))
    if ask('      Download it now? Without it the game uses supersampling. [Y/N] '):
        try: fetch(DL_URL, p, DL_SIZE, DL_SHA)
        except Stop as e: say('\n      %s%s%s\n      The builder goes on without DLSS.' % (Y, e, N))

# ---- 2: the compiler --------------------------------------------------------
def compiler():
    for d in (os.path.join(HERE, 'compiler'), os.path.join(CACHE, 'compiler')):
        cc = os.path.join(d, CC_NAME, 'bin', 'x86_64-w64-mingw32-clang.exe')
        if os.path.exists(os.path.join(d, 'ok')) and os.path.exists(cc): say('      already here'); return cc
    if QUIET: raise Stop('The compiler is missing from this download. Please install it again.')
    os.makedirs(d, exist_ok=True); z = os.path.join(d, CC_NAME + '.zip')
    if not same(z, CC_SIZE, CC_SHA):
        say('      Building needs a compiler. It is free, comes from the internet once and is only unzipped into this folder:')
        say('        file    %s.zip' % CC_NAME); say('        from    github.com/mstorsjo/llvm-mingw'); say('        size    %d MB' % round(CC_SIZE / 1e6))
        if not ask('      Download it now? [Y/N] '): raise Stop('Without a compiler the game cannot be built. You can also put the file named above into\n      ' + d)
        fetch(CC_URL, z, CC_SIZE, CC_SHA)
    with zipfile.ZipFile(z) as q:
        L = [i for i in q.infolist() if i.filename.split('/')[1] in ('bin', 'lib', 'include', 'x86_64-w64-mingw32', 'generic-w64-mingw32', 'LICENSE.TXT')]
        for n, i in enumerate(L):
            q.extract(i, d)
            if n % 40 == 0: bar(n, len(L), 'unpacking')
    open(os.path.join(d, 'ok'), 'w').close(); os.remove(z); return cc

# ---- 3: Xbox program -> C ----------------------------------------------------
def translate(xbe):
    if os.path.isdir(WORK): shutil.rmtree(WORK)
    shutil.copytree(os.path.join(HERE, 'kit'), WORK); os.makedirs(WORK + r'\game'); gen = WORK + r'\port\src\recomp\gen'; os.makedirs(gen); open(WORK + r'\game\Default.xbe', 'wb').write(xbe); shutil.move(WORK + r'\port\recomp_types.h', gen)
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith('PYTHON')}; env.update(PYTHONNOUSERSITE='1', PYTHONIOENCODING='utf-8', PYTHONDONTWRITEBYTECODE='1'); X = '../game/Default.xbe'; t = WORK + r'\xboxrecomp'
    J = [('reading the program', t, ['-m', 'tools.xbe_parser', X, '--json', '../game/Default_analysis.json'], 1), ('finding all routines', t, ['-m', 'tools.disasm', X, '--analysis-json', '../game/Default_analysis.json', '--force', '--seed-functions', '../port/eh_seeds.json'], 34), ('adding the hidden ones', WORK, ['scripts/add_funcs.py'], 1),
         ('sorting them', t, ['-m', 'tools.func_id', X], 6), ('how they call each other', t, ['-m', 'tools.abi_analysis', X], 9),
         ('writing C code', t, ['-m', 'tools.recomp', X, '--all', '--split', '250', '--game-name', 'Land of the Dead', '--gen-dir', '../port/src/recomp/gen', '--manual-functions', '../port/manual_functions.json', '--exclude-manual', '../port/src/lotd_eh_wrap.c'], 45),
         ('error handling', WORK, ['scripts/eh_patch.py'], 3), ('changes for the PC', WORK, ['scripts/patch_gen.py'], 2)]
    total = sum(j[3] for j in J); at = 0
    for what, cwd, a, w in J:
        log.write('\n>> %s\n' % ' '.join(a)); log.flush(); p = subprocess.Popen([sys.executable, '-s'] + a, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, creationflags=LOW); t0 = time.time()
        while p.poll() is None: bar(at + w * (1 - 0.5 ** ((time.time() - t0) / w)), total, what); time.sleep(.25)
        if p.returncode: raise Stop('The translation stopped at "%s".' % what)
        at += w
    n = sum(f.endswith('.c') for f in os.listdir(gen)); say('\r      %d files of C code%50s' % (n, ''))

# ---- 4: C -> exe --------------------------------------------------------------
LIBS = {'platform': 'recomp_exit_hook host_time', 'kernel': 'kernel_path kernel_pool kernel_rtl kernel_memory kernel_file kernel_missing kernel_thread kernel_sync kernel_hal kernel_guest_cpu kernel_xbox kernel_ob kernel_io kernel_crypto kernel_thunks kernel_bridge xbox_memory_layout guest_vmem recomp_trace nv2a_pb_scan nv2a_pb_exec nv2a_flip_hold nv2a_vsh_interp nv2a_combiner',
        'd3d': 'd3d8_device d3d8_gamma d3d8_resources d3d8_shaders d3d8_states d3d8_combiners d3d8_vsh', 'apu': 'apu_core apu_vp apu_dsp apu_mmio_hook apu_xaudio2 apu_wav', 'nv2a': 'nv2a_core nv2a_pgraph_d3d11 nv2a_mmio_hook',
        'usb': 'ohci usb_gamepad', 'input': 'xinput_device dualsense keyboard mkb_input input_map', 'video': 'video_player video_pump fb_present gpu_present'}
WIN = 'd3d11 dxgi dxguid d3dcompiler xinput1_4 winmm dbghelp bcrypt xaudio2_8 ole32 oleaut32 uuid mfplay mfplat mfreadwrite mfuuid mf user32 gdi32 advapi32 setupapi hid'
def build(cc):
    X = WORK + r'\xboxrecomp\src'; P = WORK + r'\port\src'; obj = WORK + r'\obj'; os.makedirs(obj)
    src = [os.path.join(X, l, n + '.c') for l, v in LIBS.items() for n in v.split()]
    src += sorted(os.path.join(P, f) for f in os.listdir(P) if f.endswith('.c')) + sorted(os.path.join(P, 'recomp', 'gen', f) for f in os.listdir(P + r'\recomp\gen') if f.endswith('.c'))
    inc = [P, P + r'\recomp', P + r'\recomp\gen', X, WORK + r'\xboxrecomp\include'] + [os.path.join(X, l) for l in [*LIBS, 'audio']]
    fl = ['-c', '-O2', '-std=gnu11', '-w', '-fno-strict-aliasing', '-fwrapv', '-fms-extensions', '-ffunction-sections', '-ffp-contract=off', '-fno-autolink', '-Wno-error=implicit-function-declaration', '-Wno-error=incompatible-pointer-types', '-Wno-error=int-conversion'] + ['-D' + d for d in 'WIN32 _WINDOWS NDEBUG WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES'.split()]
    src.sort(key=lambda f: -os.path.getsize(f)); stop = threading.Event()
    def one(f):
        if stop.is_set(): return f, 1, ''
        o = os.path.join(obj, os.path.basename(f)[:-2] + '.o'); r = subprocess.run([cc] + fl + ['-I' + i for i in inc] + [f, '-o', o], capture_output=True, text=True, errors='replace', stdin=subprocess.DEVNULL, creationflags=LOW)
        return f, r.returncode, r.stderr
    size = sum(os.path.getsize(f) for f in src); n = 0
    with ThreadPoolExecutor(max(1, min((os.cpu_count() or 4) - 1, 24))) as ex:
        for q in as_completed([ex.submit(one, f) for f in src]):
            f, rc, e = q.result()
            if e.strip(): note('--- %s\n%s' % (os.path.basename(f), e))
            if rc and not stop.is_set(): stop.set(); bad = os.path.basename(f)
            n += os.path.getsize(f); bar(n, size, os.path.basename(f))
    if stop.is_set(): raise Stop('A file could not be compiled (%s).' % bad)
    bar(size, size, 'putting it together'); rsp = os.path.join(WORK, 'link.txt'); exe = os.path.join(WORK, 'game.exe')
    open(rsp, 'w', encoding='utf-8').write('\n'.join('"%s"' % os.path.join(obj, f).replace('\\', '/') for f in sorted(os.listdir(obj))) + '\n' + '\n'.join('-l' + l for l in WIN.split()))
    r = subprocess.run([cc, '-O2', '-static', '-mwindows', '-Wl,--gc-sections', '-Wl,--stack,67108864', '-s', '@' + rsp, '-o', exe], capture_output=True, text=True, errors='replace', creationflags=LOW); note(r.stderr)
    if r.returncode: raise Stop('The parts could not be put together.')
    return exe

# ---- 6, if wanted: sharper textures --------------------------------------------
def want_sharp():
    if '--sharp' in sys.argv: return True
    if QUIET or '--quiet' in sys.argv or os.path.exists(os.path.join(OUT, 'textures.pak')): return False
    say('\n      %sSharper textures?%s The builder can also redraw the textures of your disc at four times the size.' % (B, N))
    say('      This runs last, on the graphics card: about 25 minutes on a fast one, an hour or more on others.')
    say('      It needs 2 GB more space. The game can already be played before; you can also do it later.')
    return ask('      Make them? [Y/N] ')
def sharpen(cc):
    S = os.path.join(HERE, 'kit', 'port', 'sharp'); W = os.path.join(CACHE, 'sharp'); pak = os.path.join(OUT, 'textures.pak'); umd = os.path.join(OUT, 'game', 'System', 'xboxship.umd'); exe = os.path.join(W, 'sharp.exe'); lst = os.path.join(W, 'tex.lst')
    if os.path.exists(pak): say('      already here'); return True
    if shutil.disk_usage(TOP).free < 2 << 30:
        if QUIET: raise Stop('There is not enough space for the sharper textures: 2 GB must be free. The game itself is finished. Set it up again without them, or make room first.')
        say('      %sThere is not enough space for them (2 GB).%s The game works without them.' % (Y, N)); return False
    os.makedirs(W, exist_ok=True)
    for c in ([sys.executable, '-s', '-B', os.path.join(S, 'tex_list.py'), umd, lst], [cc, '-O3', '-ffast-math', '-msse4.1', '-std=gnu11', '-w', '-static', os.path.join(S, 'sharp.c'), '-o', exe, '-ld3d11', '-ldxgi', '-ldxguid', '-ld3dcompiler']):
        r = subprocess.run(c, capture_output=True, text=True, errors='replace', creationflags=LOW); note(r.stdout + r.stderr)
        if r.returncode: raise Stop('The program for the textures could not be made. The game itself is finished and works without them.')
    p = subprocess.Popen([exe, umd, lst, os.path.join(S, 'net.bin'), os.path.join(S, 'net.hlsl'), pak], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True, errors='replace'); err = ''; first = None; bar(0, 1, 'starting')
    for l in p.stdout:
        k = l.split()
        if l[0] == 'P':
            d, a, i, n = map(int, k[1:5]); t = time.time(); first = first or (t, d); left = (a - d) * (t - first[0]) / max(d - first[1], 1)
            bar(d, a, '%d of %d%s' % (i, n, ', about %d min left' % (left // 60 + 1) if t - first[0] > 30 else ''))
        else: note(l); err = l[2:].strip() if l[0] == 'E' else err
    if p.wait():
        if QUIET: raise Stop('The sharper textures could not be made: %s. The game itself is finished. Set it up again without them to play, or with them to try again.' % (err or 'the program stopped'))
        say('\n      %sThe textures could not be made: %s.%s\n      The game itself is finished and works without them. "Make the textures sharper.bat"\n      tries again and continues where it was.' % (Y, err or 'the program stopped', N)); return False
    shutil.rmtree(W, ignore_errors=True); return True

def only_sharp():
    global STEPS
    STEPS = 2; print('%sLand of the Dead: Road to Fiddler\'s Green%s\n%sSharper textures for the game you have built.%s' % (B, N, D, N))
    if not os.path.exists(os.path.join(OUT, 'game', 'System', 'xboxship.umd')): raise Stop('There is no finished game here yet. Drop your disc image on the other file first.')
    if os.path.exists(os.path.join(OUT, 'textures.pak')): say('\nThey are already there.'); return
    step(1, 'Compiler'); cc = compiler(); done(); step(2, 'Making the textures sharper'); ok = sharpen(cc)
    if ok: done(); say('\n%sFinished.%s Start the game again to see them.' % (G, N))

def build_id():
    """Changes when a new version would make another game than the one that is there."""
    h = hashlib.sha256((CC_SHA + XBE + inspect.getsource(translate) + inspect.getsource(build)).encode()); K = os.path.join(HERE, 'kit')
    for d, D_, F in os.walk(K):
        D_[:] = sorted(x for x in D_ if x not in ('sharp', '__pycache__'))
        for f in sorted(F): p = os.path.join(d, f); h.update(os.path.relpath(p, K).encode() + open(p, 'rb').read())
    return h.hexdigest()
def extras():
    for f in os.listdir(os.path.join(HERE, 'extras')):
        a, b = os.path.join(HERE, 'extras', f), os.path.join(OUT, f)
        if not os.path.exists(b) or open(a, 'rb').read() != open(b, 'rb').read(): shutil.copy2(a, b)
def open_copy(p):
    """The player's disc image or folder; without one, what the last build kept of it."""
    kept = os.path.join(OUT, 'game')
    if p is None and os.path.exists(WHOLE): return None, open(os.path.join(kept, 'Default.xbe'), 'rb').read()
    if p is None: raise Wrong('Please choose your disc image.')
    if not os.path.exists(p): raise Wrong('That file does not exist.')
    d = (Folder if os.path.isdir(p) else Disc)(p); x = [f for f in d.files if f[0].lower() == 'default.xbe']
    if not x: raise Wrong('There is no game on this image.' if os.path.isfile(p) else 'There is no default.xbe in this folder.')
    return d, d.read(x[0][1], x[0][2])

def main():
    global STEPS, game_part
    if '--only-sharp' in sys.argv: return only_sharp()
    if not QUIET: print('%sLand of the Dead: Road to Fiddler\'s Green%s\n%sMakes the PC version out of your own Xbox disc image. Needs about 5 GB of space.%s' % (B, N, D, N))
    t0 = time.time(); step(1, 'Checking your disc image'); exe_out = os.path.join(OUT, 'Land of the Dead.exe'); bid = build_id(); sharp = '--sharp' in sys.argv; pak = os.path.exists(os.path.join(OUT, 'textures.pak'))
    if QUIET:
        tell(.01, 'Checking your copy'); game = next((a[7:] for a in sys.argv if a.startswith('--game=') and len(a) > 7), None); have = os.path.exists(exe_out) and os.path.exists(BUILT) and open(BUILT).read() == bid
        if have and (pak or not sharp): extras(); print('progress 1 Already built', flush=True); return
        if have: extras(); STEPS = 6; cc = compiler(); game_part = .01; step(6, 'Making the textures sharper'); sharpen(cc); print('progress 1 Finished', flush=True); return
        p = game and os.path.abspath(game)
    else: p = pick(); say('      ' + p)
    d, xbe = open_copy(p); h = hashlib.sha256(xbe).hexdigest(); note(h)
    if h != XBE: raise Wrong('This is an Xbox game, but not the version of Land of the Dead this port was made for.\n      Other games or changed images do not work.')
    if shutil.disk_usage(TOP).free < (5 << 30 if d else 2 << 30): raise Stop('There is not enough space here. About 5 GB must be free.')
    if any(ord(c) > 126 for c in DATA) or len(DATA) > 130: raise Stop('Please use a folder with a short path and plain letters, for example C:\\Games, and start again. This one does not work:\n      ' + DATA)
    say('      %sthe right game%s%s' % (G, N, ', %d files' % len(d.files) if d else '')); done(); sharp = sharp and not pak; game_part = .2 if sharp else 1
    step(2, 'Compiler'); cc = compiler(); dlss(); sharp = sharp or not QUIET and want_sharp(); STEPS = 5 + sharp; done()
    os.makedirs(OUT, exist_ok=True)
    if os.path.exists(BUILT): os.remove(BUILT)
    step(3, 'Unpacking the game'); d and unpack(d, xbe); done()
    step(4, 'Translating the Xbox program into PC code'); say('      The longest step: 5 minutes on a fast new processor, 15 or more on an older one.'); translate(xbe); done()
    step(5, 'Building the PC game'); exe = build(cc); extras(); q = os.path.join(CACHE, 'nvngx_dlss.dll')
    if not QUIET and same(q, DL_SIZE, DL_SHA): shutil.copy2(q, OUT)
    try: shutil.copyfile(exe, exe_out)
    except OSError: raise Stop('The game is open. Close it and start again.')
    open(BUILT, 'w').write(bid); done(); shutil.rmtree(WORK, ignore_errors=True); s = int(time.time() - t0)
    say('\n%sFinished%s in %d:%02d.\n\nStart "Land of the Dead.exe" again to play. F9 opens the settings.' % (G, N, s // 60, s % 60))
    if sharp: step(6, 'Making the textures sharper' + ('' if QUIET else ' (you can play already)')); ok = sharpen(cc); ok and (done(), say('\n%sThe textures are ready.%s Start the game again to see them.' % (G, N)))
    if QUIET: print('progress 1 Finished', flush=True)

def stopped(t):
    say('\n\n%sStopped.%s %s\n\n      Details: %s' % (R, N, t, LOG))
    if QUIET: print(re.sub(r'\s+', ' ', str(t)), flush=True)                        # the reason comes last
try: main(); rc = 0
except Wrong as e:
    if QUIET: print('wrong-input game ' + re.sub(r'\s+', ' ', str(e)), flush=True)
    else: stopped(e)
    rc = 1
except Stop as e: stopped(e); rc = 1
except KeyboardInterrupt: say('\n\nStopped by you.'); rc = 1
except Exception: note(traceback.format_exc()); stopped('Something unexpected happened. The file "%s" has the details.' % LOG); rc = 1
if '--window' in sys.argv: input('\nPress Enter to close this window. ')
sys.exit(rc)
