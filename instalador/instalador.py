r"""Instalador do Pokémon Alola PC (Sun, Moon, Ultra Sun, Ultra Moon; teste de recompilação).

Como o KarPur: o porte não traz nada do jogo. Na instalação, a partir da ROM da própria
pessoa (uma vez por jogo):
  1. confere a ROM (um dos quatro jogos de Alola, descriptografada);
  2. copia a parte do jogo que roda (o programa + os arquivos, ~3,5 GB) para jogo\<jogo>.cxi;
  3. traduz o código do jogo para C (ferramentas\extrair.py + recomp\gerar.py) e compila a DLL nativa neste PC;
  4. coloca o exe do porte, a lista de funções desligadas do jogo e um atalho "Jogar Pokémon <jogo>".
Vários jogos podem ficar na mesma pasta (um exe só; cada um com o seu cxi, a sua DLL e o seu atalho).
Depois disso a ROM não é mais necessária.

uso: Instalar.bat (janela)   ou   python -I instalador.py --auto <rom.3ds> <pasta>
     (09/12) RecompLauncher: PokemonUltraMoon-Recomp.exe --prepare --data=<dados> --rom-um=<rom> ... (sem janela;
     monta só o jogo e o código nativo em <dados>\build; ver preparar())
"""
import concurrent.futures
import os
import queue
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import traceback

# Instalador.exe (PyInstaller, pacote para outras pessoas): RAIZ = a pasta do exe, com bin\, instalador\extras\
# e compilador\ ao lado (sem Python nem MSYS2 no PC); as ferramentas de tradução vão dentro do próprio exe
CONGELADO = getattr(sys, 'frozen', False)
if CONGELADO:
    RAIZ = os.path.dirname(os.path.abspath(sys.executable))
    # (06/12, v0.4.1) a launcher update brings this Instalador.exe into the INSTALL folder (no compilador\ there): the
    # package it was first installed from (instalador_origem.txt) has the compiler, bin\ and the extras lists
    if not os.path.isdir(os.path.join(RAIZ, 'compilador')):
        try:
            with open(os.path.join(RAIZ, 'instalador_origem.txt'), encoding='utf-8') as _f:
                _pac = os.path.dirname(_f.readline().strip())
            if _pac and os.path.isdir(os.path.join(_pac, 'compilador')):
                RAIZ = _pac
        except OSError:
            pass
    AQUI = os.path.join(RAIZ, 'instalador')
else:
    AQUI = os.path.dirname(os.path.abspath(__file__))
    RAIZ = os.path.dirname(AQUI)                  # PORTE OFICIAL DO SUN & MOON
sys.path.insert(0, os.path.join(RAIZ, 'ferramentas', 'recomp'))

# os mesmos nomes do exe (porte_recomp/jogos.h): cxi instalado, DLL nativa, sufixo da lista de funções desligadas
GAMES = {
    0x00040000001B5100: {'nome': 'Pokémon Ultra Moon', 'cxi': 'momiji.cxi', 'dll': 'momiji_nativo.dll', 'suf': '', 'extras': 'extras_ultramoon.txt'},
    0x00040000001B5000: {'nome': 'Pokémon Ultra Sun', 'cxi': 'ultrasun.cxi', 'dll': 'nativo_ultrasun.dll', 'suf': '_ultrasun', 'extras': 'extras_ultrasun.txt'},
    0x0004000000164800: {'nome': 'Pokémon Sun', 'cxi': 'sun.cxi', 'dll': 'nativo_sun.dll', 'suf': '_sun', 'extras': 'extras_sunmoon.txt'},
    0x0004000000175E00: {'nome': 'Pokémon Moon', 'cxi': 'moon.cxi', 'dll': 'nativo_moon.dll', 'suf': '_moon', 'extras': 'extras_sunmoon.txt'},
}
MU = 0x200
PRECISA_GB = 6.0                                  # jogo 3,5 GB + compilação (apagada no fim)


# (23/11) English by default; Portuguese only when the game's menu was set to it (idioma=0 in the game's config.ini,
# shared by the four games). INSTALADOR_LANG=pt|en forces one (test aid)
# (22/12) fifteen languages, the numbers of porte_recomp/idiomas/idiomas.h; the texts of the others are in idiomas_motor.py, by the English text
SIGLAS = ['pt', 'en', 'es', 'fr', 'de', 'it', 'ja', 'ko', 'zh', 'nl', 'id', 'pl', 'vi', 'tr', 'ru']


def _idioma_windows():   # never chosen: the Windows language when it is one of the new ones, else English (as idiomas.h)
    try:
        import ctypes
        return {0x0A: 'es', 0x0C: 'fr', 0x07: 'de', 0x10: 'it', 0x11: 'ja', 0x12: 'ko', 0x04: 'zh', 0x13: 'nl', 0x21: 'id',
                0x15: 'pl', 0x2A: 'vi', 0x1F: 'tr', 0x19: 'ru'}.get(ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF, 'en')
    except Exception:
        return 'en'


def _idioma():
    forcado = os.environ.get('INSTALADOR_LANG')
    if forcado:
        return forcado if forcado in SIGLAS else 'en'
    # (09/12) under RecompLauncher the game's config.ini is in the data folder it gives
    for cfg in (os.path.join(os.environ.get('RECOMPLAUNCHER_DATA', ''), 'config.ini') if os.environ.get('RECOMPLAUNCHER_DATA') else None,
                os.path.join(os.environ.get('APPDATA', ''), 'Pokemon Ultra Moon', 'config.ini')):
        if not cfg:
            continue
        try:
            with open(cfg, encoding='utf-8', errors='replace') as f:
                for l in f:
                    if l.startswith('idioma='):
                        v = l.strip()[7:]
                        return SIGLAS[int(v)] if v.isdigit() and int(v) < len(SIGLAS) else 'en'
            return _idioma_windows()
        except OSError:
            pass
    return _idioma_windows()


IDIOMA = _idioma()
EN = IDIOMA != 'pt'
_EXATOS, _MOLDES = {}, []
if IDIOMA not in ('pt', 'en'):
    try:
        from idiomas_motor import TEXTOS
        for _en, _t in TEXTOS.get(IDIOMA, {}).items():
            if '{1}' in _en:   # the texts come here with the names already in place: found by their shape
                _MOLDES.append((re.compile('^' + re.sub(r'\\\{(\d)\\\}', lambda m: '(?P<n%s>.+?)' % m.group(1), re.escape(_en)) + '$', re.S), _t))
            else:
                _EXATOS[_en] = _t
    except ImportError:
        pass


def T(pt, en):
    if not EN:
        return pt
    if en in _EXATOS:
        return _EXATOS[en]
    for molde, t in _MOLDES:
        m = molde.match(en)
        if m:
            return re.sub(r'\{(\d)\}', lambda q: m.group('n' + q.group(1)), t)
    return en
EXE = 'PokemonUltraMoon-Recomp.exe'
LAUNCHER = 'Pokemon Alola PC.exe'
CFLAGS = ['-O1', '-fwrapv', '-fno-strict-aliasing', '-ffp-contract=off', '-frounding-math',
          '-fno-math-errno', '-msse2', '-w']


def prog_dir():
    """(10/12, v0.6) where the program files of this package are: the zip is flat now (the launcher, the game's exe and
    the lists next to Instalador.exe, the same files the launcher's update brings); bin\\ in the old layout / dev folder"""
    b = os.path.join(RAIZ, 'bin')
    return b if os.path.isfile(os.path.join(b, EXE)) else RAIZ


class Erro(Exception):
    pass


# (10/12, v0.6, Astra I1) closing the window in the middle: the work is asked to stop (no new step starts, the running
# tools are ended) and the WORKER cleans what it made; the window waits for it. The final swap is never cut
class Cancelado(Erro):
    pass


CANCELAR = threading.Event()
# (v0.7, Astra I05) set once the work has passed its point of no return (the game published, the update installed):
# from then on a cancel asked is not honoured - the work finishes whole instead of stopping with the new game in place
# and the rest of the old install around it
SEM_VOLTA = threading.Event()
_procs = set()
_procs_lock = threading.Lock()


def ver_cancelado():
    if CANCELAR.is_set() and not SEM_VOLTA.is_set():
        raise Cancelado(T('Instalação cancelada.', 'Installation cancelled.'))


def _sem_volta(log):
    """(v0.7, Astra I05) the point of no return: what follows finishes even if cancel is pressed"""
    if not SEM_VOLTA.is_set():
        SEM_VOLTA.set()
        if CANCELAR.is_set():
            log(T('O cancelamento chegou depois da troca: a instalação vai até o fim para não ficar pela metade.',
                  'The cancel came after the swap: the install finishes so it is not left half done.'))


def rodar(cmd, **kw):
    """subprocess.run(capture_output, text) that parar_tudo() can end"""
    ver_cancelado()
    # (v0.6) stdin = nothing: the engine reads its own stdin (the window's "cancelar"), and on Windows a child that
    # touches a pipe another process is reading from blocks until that read ends (the extractor hung there)
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, **kw)
    with _procs_lock:
        _procs.add(p)
    try:
        out, err = p.communicate()
    finally:
        with _procs_lock:
            _procs.discard(p)
    ver_cancelado()
    return subprocess.CompletedProcess(cmd, p.returncode, out, err)


def parar_tudo():
    CANCELAR.set()
    if SEM_VOLTA.is_set():   # (v0.7, Astra I05) past the point of no return: what runs now finishes
        return
    with _procs_lock:
        for p in list(_procs):
            try:
                p.kill()
            except OSError:
                pass


def versao_exe(p):
    """the version in a program's properties (the launcher and the game have one since 0.5): (0, 5, 0, 0) or None"""
    try:
        import ctypes
        from ctypes import wintypes
        v = ctypes.windll.version
        n = v.GetFileVersionInfoSizeW(p, None)
        if not n:
            return None
        buf = ctypes.create_string_buffer(n)
        if not v.GetFileVersionInfoW(p, 0, n, buf):
            return None
        ptr, ln = ctypes.c_void_p(), wintypes.UINT()
        if not v.VerQueryValueW(buf, '\\', ctypes.byref(ptr), ctypes.byref(ln)) or not ptr.value:
            return None
        ffi = (ctypes.c_uint32 * 4).from_address(ptr.value)   # signature, struct version, file version MS, LS
        if ffi[0] != 0xFEEF04BD:
            return None
        return (ffi[2] >> 16, ffi[2] & 0xFFFF, ffi[3] >> 16, ffi[3] & 0xFFFF)
    except Exception:
        return None


def versao_txt(v):
    if not v:
        return T('anterior à 0.5', 'older than 0.5')
    return '.'.join(str(x) for x in (v[:3] if v[3] == 0 else v))


def conferir_rom(path):
    with open(path, 'rb') as f:
        h = f.read(0x200)
        if len(h) < 0x200 or h[0x100:0x104] != b'NCSD':
            raise Erro(T('Esse arquivo não é uma ROM de 3DS (.3ds).', 'That file is not a 3DS ROM (.3ds).'))
        off, size = struct.unpack_from('<II', h, 0x120)
        f.seek(off * MU)
        n = f.read(0x200)
        if n[0x100:0x104] != b'NCCH':
            raise Erro(T('A ROM parece danificada (a parte principal não foi encontrada).', 'The ROM looks damaged (its main part was not found).'))
        pid = struct.unpack_from('<Q', n, 0x118)[0]
        if pid not in GAMES:
            raise Erro(T(f'Essa ROM não é Pokémon Sun, Moon, Ultra Sun ou Ultra Moon (código do jogo {pid:016X}).', f'That ROM is not Pokémon Sun, Moon, Ultra Sun or Ultra Moon (game code {pid:016X}).'))
        if not n[0x18F] & 4:
            raise Erro(T('Essa ROM está criptografada. Use a sua cópia descriptografada (extraída do seu console).', 'That ROM is encrypted. Use your decrypted copy (dumped from your console).'))
        return dict(GAMES[pid], offset=off * MU, tamanho=size * MU, program_id=pid)


def achar_gcc():
    # the one that comes with the package first (the same gcc 16.2 the port was tested with)
    for c in (os.path.join(RAIZ, 'compilador', 'bin', 'gcc.exe'), shutil.which('gcc'),
              r'C:\msys64\ucrt64\bin\gcc.exe', r'C:\msys64\mingw64\bin\gcc.exe'):
        if c and os.path.exists(c):
            return c
    return None


# (04/12, Astra 6ª #29/#30) each run has its own names: what a failed run cleans up is only what it created, and the
# game (cxi) and its native code (dll) of a previous install are replaced only at the very end, together
RUN = f'{os.getpid()}_{int(time.time())}'


def _recentes_sao_os_daqui(src, dst):
    """(Astra 6ª #31) copy the shared program only when the package's copy is not older than the one installed (an
    install updated by the launcher keeps its newer exe when an older package installs another game)"""
    try:
        return not os.path.exists(dst) or os.path.getmtime(src) >= os.path.getmtime(dst) - 120
    except OSError:
        return True


APPDATA_JOGO = os.path.join(os.environ.get('APPDATA', ''), 'Pokemon Ultra Moon')   # the game's data (saves, config)
NOVA, ANTERIOR, MARCA = 'atualizacao_nova', 'atualizacao_anterior', 'atualizacao_em_andamento.txt'   # as the launcher


def _mesma_pasta(a, b):
    try:
        return os.path.samefile(a, b)
    except OSError:
        return os.path.normcase(os.path.abspath(a)) == os.path.normcase(os.path.abspath(b))


def _jogo_aberto():
    """the game holds this mutex while it runs (main.cpp)"""
    try:
        import ctypes
        h = ctypes.windll.kernel32.OpenMutexW(0x00100000, False, 'Local\\PokemonAlolaPC_jogo')
        if h:
            ctypes.windll.kernel32.CloseHandle(h)
            return True
    except Exception:
        pass
    return False


def _confere_livre(dest):
    """(20/11) the game / launcher of this folder open: their files cannot be replaced - say so before doing anything"""
    msg = T('O jogo ou o launcher desta pasta está aberto. Feche os dois e tente de novo.',
            'The game or the launcher in this folder is open. Close both and try again.')
    if _jogo_aberto():
        raise Erro(msg)
    fs = [os.path.join(dest, EXE), os.path.join(dest, LAUNCHER)]
    fs += [os.path.join(dest, g['dll']) for g in GAMES.values()] + [os.path.join(dest, 'jogo', g['cxi']) for g in GAMES.values()]
    for f in fs:
        if os.path.exists(f):
            try:
                open(f, 'r+b').close()
            except PermissionError:
                raise Erro(msg)


MARCA_COMPILACAO = '.alola_pc_compilacao'   # (v0.7, Astra I03) inside each compilacao_<run>: it is ours


def _limpa_sobras(dest):
    """leftovers of an earlier run of THIS installer that was killed. (v0.7, Astra I03) only this port's exact names - a
    game's native code / its update's, a game's .cxi, our compilation folder - never anything else that merely looks
    alike (a folder chosen by mistake may hold the user's files). (Astra I02) an ".anterior" whose final file is GONE is
    the only copy left of it (a publish cut in the middle): it is put back, not deleted. A file in use stays"""
    dlls = {g['dll'] for g in GAMES.values()} | {u['dll'] for u in ATUALIZACOES.values()}
    cxis = {g['cxi'] for g in GAMES.values()}
    for base, nomes, sufixos in ((dest, dlls, ('nova', 'anterior')), (os.path.join(dest, 'jogo'), cxis, ('parcial', 'anterior'))):
        try:
            lista = os.listdir(base) if os.path.isdir(base) else []
        except OSError:
            continue
        for f in lista:
            m = re.fullmatch(r'(.+)\.(parcial|nova|anterior)\.(\d+_\d+)', f)
            if not m or m.group(1) not in nomes or m.group(2) not in sufixos or m.group(3) == RUN:
                continue
            p, final = os.path.join(base, f), os.path.join(base, m.group(1))
            try:
                if m.group(2) == 'anterior' and not os.path.exists(final):
                    os.replace(p, final)   # (I02) the only copy left: back in place
                else:
                    os.remove(p)
            except OSError:
                pass
    try:
        lista = os.listdir(dest) if os.path.isdir(dest) else []
    except OSError:
        lista = []
    for f in lista:
        p = os.path.join(dest, f)
        if not re.fullmatch(r'compilacao_\d+_\d+', f) or f == 'compilacao_' + RUN or not os.path.isdir(p):
            continue
        try:
            dentro = set(os.listdir(p))
        except OSError:
            continue
        # ours: it has our mark, or (folders of before the mark) exactly what the compilation makes there
        if MARCA_COMPILACAO in dentro or (dentro and dentro <= {'extraido', 'c'}):
            shutil.rmtree(p, ignore_errors=True)


# ---- (10/12, v0.6) the install folder's program, replaced as the launcher's update does it: one at a time per folder
# (the same lock name as the launcher), the new files first in atualizacao_nova, each old one kept in
# atualizacao_anterior, a mark on disk while swapping (a cut swap is finished or undone by the next run or launcher)
def _nome_trava(dest):
    """Local\\PokemonAlolaPC_atualizando_<FNV-1a of the folder, lower case, UTF-16> - the launcher computes the same"""
    p = os.path.abspath(dest).rstrip('\\/').lower().encode('utf-16-le')
    h = 0x811C9DC5
    for i in range(0, len(p), 2):
        h = ((h ^ (p[i] | p[i + 1] << 8)) * 0x01000193) & 0xFFFFFFFF
    return f'Local\\PokemonAlolaPC_atualizando_{h:08x}'


_TRAVAS = {}   # (v0.7, Astra I04) the folder locks this process holds: name -> how many holders (reentrant)


class Trava:
    def __init__(self, dest):
        import ctypes
        self.nome = _nome_trava(dest)
        self.aninhada = self.nome in _TRAVAS   # already held by this process (the whole operation): just counted
        self.h = None
        if self.aninhada:
            _TRAVAS[self.nome] += 1
            return
        self.k = ctypes.WinDLL('kernel32', use_last_error=True)
        self.k.CreateMutexW.restype = ctypes.c_void_p
        self.k.ReleaseMutex.argtypes = self.k.CloseHandle.argtypes = [ctypes.c_void_p]
        self.h = self.k.CreateMutexW(None, True, _nome_trava(dest))
        err = ctypes.get_last_error()
        if not self.h:   # (Astra L2) a failure to lock is not "nobody else is updating"
            raise Erro(T('Não consegui travar a pasta para atualizar (erro do Windows %d).' % err,
                         'Could not lock the folder to update it (Windows error %d).' % err))
        if err == 183:   # ERROR_ALREADY_EXISTS: someone else holds it
            self.k.CloseHandle(self.h)
            self.h = None
            raise Erro(T('Outra atualização desta pasta está em andamento (o launcher?). Espere ela terminar.',
                         'Another update of this folder is in progress (the launcher?). Wait for it to finish.'))
        _TRAVAS[self.nome] = 1

    def soltar(self):
        if self.aninhada:
            if self.nome in _TRAVAS:
                _TRAVAS[self.nome] -= 1
            self.aninhada = False
            return
        if self.h:
            self.k.ReleaseMutex(self.h)
            self.k.CloseHandle(self.h)
            self.h = None
            _TRAVAS.pop(self.nome, None)


def _grava_marca(dest, fase):
    """(v0.7, Astra I11) written whole or not at all: a temporary next to it, flushed, then renamed over the mark (a cut
    write leaves the old mark, never an empty / half one)"""
    marca = os.path.join(dest, MARCA)
    with open(marca + '.tmp', 'w', encoding='ascii') as f:
        f.write(fase)
        f.flush()
        os.fsync(f.fileno())
    os.replace(marca + '.tmp', marca)


def _arquivos(base, estrito=False):
    """the files under base (relative paths). (v0.7, Astra I08) estrito: a folder that cannot be listed is an error, not
    "nothing there" (a recovery must never finish with part of its files unseen)"""
    out, erros = [], []
    for d, _, fs in os.walk(base, onerror=erros.append):
        for f in fs:
            out.append(os.path.relpath(os.path.join(d, f), base))
    if estrito and erros and not (len(erros) == 1 and isinstance(erros[0], FileNotFoundError) and not os.path.exists(base)):
        raise OSError(T(f'não consegui listar a pasta {erros[0].filename}', f'could not list the folder {erros[0].filename}') + f' ({erros[0].strerror})')
    return out


CRIADOS = '.criados.txt'   # (v0.7, Astra I09) in ANTERIOR: the files the swap ADDED (the old version did not have them)


def _anota_criado(ant, rel):
    """written (and flushed) BEFORE the new file goes in: a revert after a restart removes it too"""
    os.makedirs(ant, exist_ok=True)
    with open(os.path.join(ant, CRIADOS), 'a', encoding='utf-8') as f:
        f.write(rel + '\n')
        f.flush()
        os.fsync(f.fileno())


def recupera_troca(dest):
    """an update cut in the middle (here or in the launcher): finished ("trocando") or undone ("voltando")"""
    marca = os.path.join(dest, MARCA)
    if not os.path.exists(marca):
        return
    pendente = T('Uma atualização anterior desta pasta ficou pela metade e não consegui terminá-la. Feche o jogo e o '
                 'launcher (e o antivírus, se ele estiver segurando arquivos) e tente de novo. Nada foi apagado.',
                 'An earlier update of this folder was cut in the middle and could not be finished. Close the game and '
                 'the launcher (and the antivirus, if it holds files) and try again. Nothing was deleted.')
    try:
        with open(marca, encoding='ascii', errors='replace') as f:
            fase = f.read().strip()
    except OSError:
        raise Erro(pendente)
    # (v0.7, Astra I11) only the two phases this code writes; anything else (a damaged mark) is left as it is, with the
    # old and new copies - never a guess that could delete the only good one
    if fase not in ('trocando', 'voltando'):
        raise Erro(T(f'A marca de uma atualização anterior desta pasta está danificada ("{fase[:20]}"). Os arquivos guardados '
                     f'estão em {ANTERIOR} e {NOVA}: nada foi apagado. Reinstale o programa nesta pasta.',
                     f'The mark of an earlier update of this folder is damaged ("{fase[:20]}"). The kept files are in {ANTERIOR} '
                     f'and {NOVA}: nothing was deleted. Reinstall the program in this folder.'))
    nova, ant = os.path.join(dest, NOVA), os.path.join(dest, ANTERIOR)
    ok = True
    try:   # (v0.7, Astra I08) a folder that cannot be listed: stop and keep everything
        lista = _arquivos(nova if fase == 'trocando' else ant, estrito=True)
    except OSError:
        raise Erro(pendente)
    if fase == 'trocando':
        for rel in lista:
            alvo = os.path.join(dest, rel)
            try:
                if not os.path.exists(os.path.join(ant, rel)) and os.path.exists(alvo):
                    os.makedirs(os.path.dirname(os.path.join(ant, rel)), exist_ok=True)
                    os.replace(alvo, os.path.join(ant, rel))
                os.makedirs(os.path.dirname(alvo), exist_ok=True)
                os.replace(os.path.join(nova, rel), alvo)
            except OSError:
                ok = False
    else:
        for rel in lista:
            if rel == CRIADOS:
                continue
            try:
                os.makedirs(os.path.dirname(os.path.join(dest, rel)), exist_ok=True)
                os.replace(os.path.join(ant, rel), os.path.join(dest, rel))
            except OSError:
                ok = False
        # (v0.7, Astra I09) the files the swap had added go too: the folder is again what it was before
        try:
            with open(os.path.join(ant, CRIADOS), encoding='utf-8', errors='replace') as f:
                criados = [l.strip() for l in f if l.strip()]
        except FileNotFoundError:
            criados = []
        except OSError:
            ok, criados = False, []
        for rel in criados:
            alvo = os.path.normpath(os.path.join(dest, rel))
            if not alvo.startswith(os.path.normpath(dest) + os.sep):   # (only inside the install folder)
                continue
            try:
                if os.path.exists(alvo):
                    os.remove(alvo)
            except OSError:
                ok = False
    if not ok:
        raise Erro(pendente)
    os.remove(marca)


def arquivos_do_programa():
    """(published path, source) of everything an install folder gets from this package: the launcher, the game's exe,
    the lists, the controller icons and (so the folder can add games and rebuild by itself) Instalador.exe, the
    compiler and the extras lists"""
    pd = prog_dir()
    out = [(n, os.path.join(pd, n)) for n in (LAUNCHER, EXE) if os.path.isfile(os.path.join(pd, n))]
    out += [(f, os.path.join(pd, f)) for f in sorted(os.listdir(pd)) if re.fullmatch(r'recomp_desligar(_\w+)?\.txt', f)]
    for pasta, base in (('icones_controle', pd), ('compilador', RAIZ), (os.path.join('instalador', 'extras'), RAIZ)):
        raiz = os.path.join(base, pasta)
        if os.path.isdir(raiz):
            out += [(os.path.join(pasta, r), os.path.join(raiz, r)) for r in _arquivos(raiz)]
    if CONGELADO:   # (v0.6) the window (Instalador.exe, C++) and this engine (instalador_motor.exe)
        for n in ('Instalador.exe', 'instalador_motor.exe'):
            if os.path.isfile(os.path.join(RAIZ, n)):
                out.append((n, os.path.join(RAIZ, n)))
    return out


def _igual(src, dst):
    """(v0.7, Astra I12) the same CONTENT: the size first (quick no), then the bytes - the size and the second of the
    date alone let a damaged file with the same size be skipped by a repair"""
    try:
        if os.stat(src).st_size != os.stat(dst).st_size:
            return False
        with open(src, 'rb') as a, open(dst, 'rb') as b:
            while True:
                x, y = a.read(1 << 20), b.read(1 << 20)
                if x != y:
                    return False
                if not x:
                    return True
    except OSError:
        return False


def _confere_pacote():
    """(v0.7, Astra I14) everything an install folder needs from this package, checked BEFORE anything there is
    touched: a package missing a piece is said by name (before: the piece was just left out and the old one stayed)"""
    pd = prog_dir()
    faltam = [n for n in (EXE, LAUNCHER) if not os.path.isfile(os.path.join(pd, n))]
    faltam += [p for p, base in (('icones_controle', pd), ('compilador', RAIZ), (os.path.join('instalador', 'extras'), RAIZ))
               if not os.path.isdir(os.path.join(base, p))]
    if CONGELADO:
        faltam += [n for n in ('Instalador.exe', 'instalador_motor.exe') if not os.path.isfile(os.path.join(RAIZ, n))]
    if faltam:
        raise Erro(T('O pacote do instalador está incompleto (falta: ' + ', '.join(faltam) + '). Baixe o pacote de novo e '
                     'extraia tudo antes de abrir o Instalador.exe. Nada foi mudado.',
                     'The installer package is incomplete (missing: ' + ', '.join(faltam) + '). Download the package again and '
                     'extract everything before opening Instalador.exe. Nothing was changed.'))


def _backup_saves(log):
    """(as the launcher's update) a checked copy of each game's save before the program is replaced; a copy that fails
    stops the update"""
    stamp = time.strftime('%Y%m%d_%H%M%S')
    for pid, g in GAMES.items():
        s = os.path.join(APPDATA_JOGO, 'sdmc', 'Nintendo 3DS', '0' * 32, '0' * 32, 'title', '00040000',
                         f'{pid & 0xFFFFFFFF:08x}', 'data', '00000001', 'main')
        try:
            os.stat(s)
        except FileNotFoundError:
            continue
        except OSError as e:   # (as Astra L3) a save that cannot be looked at is not "no save"
            raise Erro(T(f'Não consegui ler o save do {g["nome"]} ({e.strerror}): nada foi trocado.',
                         f'Could not read the save of {g["nome"]} ({e.strerror}): nothing was replaced.'))
        d = os.path.join(APPDATA_JOGO, 'backups', g['nome'].replace('Pokémon ', ''))
        # (v0.7, Astra I15) the final name is RESERVED (created exclusively: two installs at the same second never pick
        # the same one) and the copy goes through a temporary of this run only, then replaces the reservation
        nome, tmp, reservado = None, None, False
        try:
            os.makedirs(d, exist_ok=True)
            i = 1
            while True:
                nome = os.path.join(d, f'main_{stamp}_antes_atualizar' + (f'_{i}' if i > 1 else '') + '.bin')
                try:
                    open(nome, 'xb').close()
                    reservado = True
                    break
                except FileExistsError:
                    i += 1
            tmp = nome + '.parcial.' + RUN
            shutil.copyfile(s, tmp)
            with open(s, 'rb') as a, open(tmp, 'rb') as b:
                if a.read() != b.read():
                    raise OSError(T('a cópia saiu diferente do original', 'the copy came out different from the original'))
            os.replace(tmp, nome)
        except OSError:
            for p in ([tmp] if tmp else []) + ([nome] if reservado else []):
                try:
                    os.remove(p)
                except OSError:
                    pass
            raise Erro(T(f'Não consegui fazer o backup do save do {g["nome"]} (disco cheio ou pasta sem permissão?): '
                         'nada foi trocado.',
                         f'Could not back up the save of {g["nome"]} (disk full or folder without permission?): nothing '
                         'was replaced.'))
        log(T(f'Backup do save do {g["nome"]}: {nome}', f'Backup of the {g["nome"]} save: {nome}'))


def _pacote_mais_velho(dest):
    """(v0.7, Astra J05) the program in dest is newer than this package's (by version, or by date when one has no
    version): the ONE rule for copiar_programa and atualizar"""
    pd = prog_dir()
    if not os.path.exists(os.path.join(dest, EXE)):
        return False
    v_pac, v_dest = versao_exe(os.path.join(pd, EXE)), versao_exe(os.path.join(dest, EXE))
    return bool((v_pac and v_dest and v_dest > v_pac) or
                ((not v_pac or not v_dest) and not _recentes_sao_os_daqui(os.path.join(pd, EXE), os.path.join(dest, EXE))))


def copiar_programa(dest, log, progresso, p0=0.0, p1=1.0):
    """the program of this package into the install folder; False when nothing was copied (same folder, or the folder
    has a newer version)"""
    pd = prog_dir()
    if _mesma_pasta(pd, dest):
        log(T('O programa desta pasta já é o deste pacote.', "This folder's program is already this package's."))
        return False
    _confere_pacote()   # (v0.7, Astra I14) before anything is touched
    nova, ant = os.path.join(dest, NOVA), os.path.join(dest, ANTERIOR)
    # (v0.7, Astra I07) the lock and a cut update's recovery FIRST, then the plan made from the files as they are now
    # (before: the plan came from the state before the recovery, and a file the recovery put back was left out)
    trava = Trava(dest)
    try:
        recupera_troca(dest)
        v_pac, v_dest = versao_exe(os.path.join(pd, EXE)), versao_exe(os.path.join(dest, EXE))
        if _pacote_mais_velho(dest):
            log(T(f'O programa desta pasta ({versao_txt(v_dest)}) é mais novo que o deste pacote ({versao_txt(v_pac)}): mantido.',
                  f"The program in this folder ({versao_txt(v_dest)}) is newer than this package's ({versao_txt(v_pac)}): kept."))
            return False
        tinha = os.path.exists(os.path.join(dest, EXE)) or os.path.exists(os.path.join(dest, LAUNCHER))
        arqs = [(rel, src) for rel, src in arquivos_do_programa() if not _igual(src, os.path.join(dest, rel))]
        shutil.rmtree(nova, ignore_errors=True)
        shutil.rmtree(ant, ignore_errors=True)
        if tinha:
            _backup_saves(log)
        for i, (rel, src) in enumerate(arqs):   # the new files first, in a folder of their own
            ver_cancelado()
            os.makedirs(os.path.dirname(os.path.join(nova, rel)), exist_ok=True)
            shutil.copy2(src, os.path.join(nova, rel))
            progresso(p0 + (p1 - p0) * 0.9 * (i + 1) / max(1, len(arqs)),
                      T(f'Copiando o programa: {i + 1} de {len(arqs)} arquivos', f'Copying the program: {i + 1} of {len(arqs)} files'))
        ver_cancelado()
        # from here on nothing is cut short: every file goes in, or every old one comes back
        _grava_marca(dest, 'trocando')
        feitos = []
        atual_preso = False   # (v0.6.1, Astra I01) the current file's old copy could not go back: it is still in ANTERIOR
        try:
            for i, (rel, _) in enumerate(arqs):
                alvo = os.path.join(dest, rel)
                velho = os.path.exists(alvo)
                if velho:
                    os.makedirs(os.path.dirname(os.path.join(ant, rel)), exist_ok=True)
                    os.replace(alvo, os.path.join(ant, rel))
                else:
                    _anota_criado(ant, rel)   # (v0.7, Astra I09) a file the old version did not have
                try:   # from the moment the old file is aside until the new one is in: a failure puts it back
                    if os.environ.get('INSTALADOR_TESTE_FALHA_TROCA') == str(i):   # (test aid)
                        raise OSError('falha de teste na troca')
                    os.makedirs(os.path.dirname(alvo), exist_ok=True)
                    os.replace(os.path.join(nova, rel), alvo)
                except OSError:
                    if velho:
                        try:
                            if os.environ.get('INSTALADOR_TESTE_FALHA_VOLTA') == str(i):   # (test aid)
                                raise OSError('falha de teste na volta')
                            os.replace(os.path.join(ant, rel), alvo)
                        except OSError:
                            atual_preso = True
                    raise
                feitos.append((rel, velho))
        except OSError as e:
            _grava_marca(dest, 'voltando')
            voltou = not atual_preso
            for rel, velho in reversed(feitos):
                try:
                    if velho:
                        os.replace(os.path.join(ant, rel), os.path.join(dest, rel))
                    else:
                        os.remove(os.path.join(dest, rel))
                except OSError:
                    voltou = False
            if voltou:
                os.remove(os.path.join(dest, MARCA))
                shutil.rmtree(nova, ignore_errors=True)
                shutil.rmtree(ant, ignore_errors=True)
                raise Erro(T(f'Não consegui trocar os arquivos ({e}); a versão anterior foi mantida. Feche o jogo e o launcher '
                             '(e o antivírus, se ele estiver segurando arquivos) e tente de novo.',
                             f'Could not replace the files ({e}); the previous version was kept. Close the game and the launcher '
                             '(and the antivirus, if it holds files) and try again.'))
            # (some old file could not go back: the mark "voltando" and the old copies STAY - the next installer or
            # launcher finishes putting them back. Never "kept" when it was not)
            raise Erro(T(f'A troca dos arquivos falhou ({e}) e alguns arquivos antigos ainda não voltaram. Eles estão guardados: '
                         'feche o jogo, o launcher e o antivírus e abra o instalador (ou o launcher) de novo para terminar a recuperação.',
                         f'Replacing the files failed ({e}) and some old files have not gone back yet. They are kept: close the '
                         'game, the launcher and the antivirus and open the installer (or the launcher) again to finish the recovery.'))
        # (v0.7, Astra I13) the generator's stamp goes in with the program, under the lock and before the swap is
        # declared done (a failure here leaves the "trocando" mark: the next run finishes it)
        carimbo = os.path.join(dest, 'nativo_versao.txt')
        with open(carimbo + '.tmp', 'w', encoding='ascii') as f:
            f.write(GERADOR_VERSAO + '\n')
            f.flush()
            os.fsync(f.fileno())
        os.replace(carimbo + '.tmp', carimbo)
        os.remove(os.path.join(dest, MARCA))
        shutil.rmtree(nova, ignore_errors=True)
        shutil.rmtree(ant, ignore_errors=True)
    finally:
        trava.soltar()
    progresso(p1, T('Programa copiado.', 'Program copied.'))
    log(T(f'Programa {versao_txt(v_pac)} copiado ({len(arqs)} arquivos novos ou mudados).',
          f'Program {versao_txt(v_pac)} copied ({len(arqs)} new or changed files).'))
    return True


def _abre_no_compilador(p):
    """(24/12) gcc opens any path, but its assembler and linker (as.exe, ld.exe) only the ones the Windows code page can write: a user
    called "Nguyễn" on an English Windows could never install (the default folder is inside the user's one)"""
    try:
        import ctypes
        p.encode('ascii' if ctypes.windll.kernel32.GetACP() == 65001 else 'mbcs')
        return True
    except (UnicodeEncodeError, LookupError):
        return False


def _limpa_desvios():
    """what a run that was killed left in ProgramData (our exact name, more than a day old): the link goes, never what it points to"""
    for b in (os.environ.get('ProgramData'), os.environ.get('PUBLIC')):
        try:
            nomes = [n for n in os.listdir(b or '.') if b and re.fullmatch(r'AlolaPC_\d+_\d+', n) and time.time() - os.path.getmtime(os.path.join(b, n)) > 86400]
        except OSError:
            continue
        for n in nomes:
            for limpa, alvo in ((os.rmdir, 'c'), (lambda x: shutil.rmtree(x, ignore_errors=True), 'g'), (os.rmdir, '')):
                try:
                    limpa(os.path.join(b, n, alvo))
                except OSError:
                    pass


class Desvio:
    """a plain name for the compiler to work through, when the real paths have letters it cannot open: a link to the work folder (nothing is
    copied) and, if the compiler itself is in such a place, a copy of it (78 MB). fechar() removes both, never what the link points to"""
    def __init__(self, trabalho, gcc):
        import tempfile
        self.trabalho, self.gcc, self.temp, self.base = trabalho, gcc, None, None
        gcc_ruim = not _abre_no_compilador(gcc)
        if _abre_no_compilador(trabalho) and not gcc_ruim and _abre_no_compilador(tempfile.gettempdir()):
            return
        import _winapi
        _limpa_desvios()
        for b in (os.environ.get('ProgramData'), os.environ.get('PUBLIC'), os.path.splitdrive(trabalho)[0] + os.sep):
            if not b or not _abre_no_compilador(b):
                continue
            base = os.path.join(b, 'AlolaPC_' + RUN)
            try:
                os.makedirs(base)
                self.base = base
                self.link = os.path.join(base, 'c')
                _winapi.CreateJunction(trabalho, self.link)
                self.temp = os.path.join(self.link, 'tmp')
                os.makedirs(self.temp, exist_ok=True)
                self.trabalho = self.link
                if gcc_ruim:
                    raiz = os.path.dirname(os.path.dirname(gcc))
                    shutil.copytree(raiz, os.path.join(base, 'g'))
                    self.gcc = os.path.join(base, 'g', 'bin', os.path.basename(gcc))
                return
            except OSError:
                self.fechar()
                self.trabalho, self.gcc, self.temp = trabalho, gcc, None

    def fechar(self):
        if not self.base:
            return
        try:
            os.rmdir(self.link)   # (only the link)
        except OSError:
            pass
        shutil.rmtree(os.path.join(self.base, 'g'), ignore_errors=True)
        try:
            os.rmdir(self.base)
        except OSError:
            pass
        self.base = None


def _gerar_nativo(fonte, info, dest, progresso, a, b):
    """the game's code (from the ROM or the installed .cxi) translated to C and compiled into a new DLL next to the
    final one (<dll>.nova.<run>); progresso goes from a to b. Returns that file's path"""
    gcc = achar_gcc()
    if not gcc:
        raise Erro(T('Não achei o compilador (pasta "compilador" ao lado do instalador). Baixe o pacote de novo '
                     'e extraia tudo antes de abrir o Instalador.exe.',
                     'Could not find the compiler (the "compilador" folder next to the installer). Download the package again '
                     'and extract everything before opening Instalador.exe.'))
    if not CONGELADO:
        try:
            import capstone  # noqa: F401
        except ImportError:
            subprocess.check_call([sys.executable, '-m', 'pip', 'install', '--user', 'capstone'], stdin=subprocess.DEVNULL)

    def prog(x, t):
        progresso(a + (b - a) * x, t)

    py = [sys.executable, '-I']
    if os.path.basename(sys.executable).lower() == 'pythonw.exe':   # (the window runs in pythonw: use python.exe)
        alt = os.path.join(os.path.dirname(sys.executable), 'python.exe')
        if os.path.exists(alt):
            py = [alt, '-I']

    def ferramenta(nome, *args):   # extrair / gerar: inside the exe when packaged, the .py files otherwise
        if CONGELADO:
            return [sys.executable, '--ferramenta', nome] + list(args)
        script = os.path.join(RAIZ, 'ferramentas', 'extrair.py') if nome == 'extrair' else \
            os.path.join(RAIZ, 'ferramentas', 'recomp', nome + '.py')
        return py + [script] + list(args)
    sem_janela = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    # (0.8, issue #32) the tools talk UTF-8 both ways (a Chinese Windows defaults to GBK and the report has 'ç')
    utf8 = dict(creationflags=sem_janela, env=dict(os.environ, PYTHONIOENCODING='utf-8:replace'), encoding='utf-8', errors='replace')

    # what the translator needs: the exheader, the code and the modules (.cro)
    comp = os.path.join(dest, 'compilacao_' + RUN)
    os.makedirs(comp, exist_ok=True)
    with open(os.path.join(comp, MARCA_COMPILACAO), 'w', encoding='ascii') as f:   # (v0.7, Astra I03) ours
        f.write(RUN + '\n')
    ext = os.path.join(comp, 'extraido')
    prog(0.0, T('Lendo o código do jogo...', 'Reading the game code...'))
    r = rodar(ferramenta('extrair', fonte, ext), **utf8)
    if r.returncode:
        raise Erro(T(f'A leitura do código falhou (código {r.returncode:#x}):', f'Reading the code failed (code {r.returncode:#x}):') + f'\n{(r.stdout + r.stderr)[-2000:]}')

    # translate (ARM -> C), the whole game: main program + modules
    prog(0.04, T('Traduzindo o código do jogo para C (cerca de 1 minuto)...', 'Translating the game code to C (about 1 minute)...'))
    out_c = os.path.join(comp, 'c')
    # extra entry points found by playing (instalador\extras): what takes the game from ~96% to 98-99% native
    extras = os.path.join(AQUI, 'extras', info['extras'])
    opc = ['--generoso'] + (['--extras', extras] if os.path.exists(extras) else [])
    r = rodar(ferramenta('gerar', ext, out_c, *opc), **utf8)
    if r.returncode:
        raise Erro(T(f'A tradução falhou (código {r.returncode:#x}):', f'The translation failed (code {r.returncode:#x}):') + f'\n{(r.stdout + r.stderr)[-2000:]}')
    fontes = sorted(f for f in os.listdir(out_c) if f.endswith('.c') and (f.startswith('funcoes_') or f in ('tabela.c', 'runtime_host.c')))

    # compile (in parallel) and link the native DLL of this game
    desvio = Desvio(comp, gcc)
    try:
        dll_nova = _compilar(desvio, out_c, fontes, info, dest, prog, sem_janela)
    finally:
        desvio.fechar()
    shutil.rmtree(comp, ignore_errors=True)
    prog(1.0, T('Biblioteca nativa compilada.', 'Native library compiled.'))
    return dll_nova


def _compilar(desvio, out_c, fontes, info, dest, prog, sem_janela):
    """the C files -> <dest>\\<dll>.nova.<run>"""
    gcc, pasta = desvio.gcc, os.path.join(desvio.trabalho, 'c')
    env = dict(os.environ)
    env['PATH'] = os.path.dirname(gcc) + os.pathsep + env.get('PATH', '')
    if desvio.temp:
        env['TEMP'] = env['TMP'] = env['TMPDIR'] = desvio.temp
    feitos = [0]
    lock = threading.Lock()

    def compilar(fn):
        r = rodar([gcc] + CFLAGS + ['-c', fn, '-o', fn + '.o'], cwd=pasta, env=env, creationflags=sem_janela)
        if r.returncode:
            raise Erro(T(f'O compilador falhou em {fn}:', f'The compiler failed on {fn}:') + f'\n{r.stderr[-2000:]}')
        with lock:
            feitos[0] += 1
            prog(0.06 + 0.88 * feitos[0] / len(fontes), T(f'Compilando: {feitos[0]} de {len(fontes)} partes', f'Compiling: {feitos[0]} of {len(fontes)} parts'))

    workers = max(1, min(len(fontes), 8, (os.cpu_count() or 4) - 1))   # (at most 8: the PC stays usable)
    with concurrent.futures.ThreadPoolExecutor(workers) as ex:
        list(ex.map(compilar, fontes))
    prog(0.95, T('Ligando a biblioteca nativa...', 'Linking the native library...'))
    objs = [f + '.o' for f in fontes]
    if os.environ.get('INSTALADOR_TESTE_FALHA') == 'ligacao':   # (test aid: a failure after the copy and the compile)
        raise Erro('falha de teste na ligação')
    dll_nova = os.path.join(dest, info['dll']) + '.nova.' + RUN
    # (24/12) linked in the work folder, by its bare name, and then moved (the same disk): the final path is not the linker's business
    r = rodar([gcc, '-shared', '-s', '-o', 'nativo.dll'] + objs, cwd=pasta, env=env, creationflags=sem_janela)
    if r.returncode:
        raise Erro(T('A ligação falhou:', 'Linking failed:') + f'\n{r.stderr[-2000:]}')
    os.replace(os.path.join(out_c, 'nativo.dll'), dll_nova)
    if not _dll_valida(dll_nova):   # a real Windows DLL, not an empty / cut file (v0.7, Astra R01: the PE header checked)
        raise Erro(T('A biblioteca nativa saiu incompleta. Instale de novo.', 'The native library came out incomplete. Install again.'))
    return dll_nova


def _publicar(pares):
    """(04/12, Astra 6ª #30) new files in place together (the game and its native code): the old ones are kept aside
    until all are in, and come back if any fails"""
    trocados = []
    try:
        for novo, final in pares:
            if os.path.exists(final):
                os.replace(final, final + '.anterior.' + RUN)
                trocados.append((final, True))
            else:
                trocados.append((final, False))
            os.replace(novo, final)
    except OSError:
        for final, tinha in reversed(trocados):
            try:
                if tinha:
                    os.replace(final + '.anterior.' + RUN, final)
                elif os.path.exists(final):
                    os.remove(final)
            except OSError:
                pass
        raise
    for final, tinha in trocados:
        if tinha:
            try:
                os.remove(final + '.anterior.' + RUN)
            except OSError:
                pass


def _depois_de_instalar(dest, log):
    """what an install folder keeps for later: where the installer is, the folder itself (the next installer finds it),
    the desktop shortcut"""
    if CONGELADO:   # the launcher's "Instalar jogo..." opens an installer again (it prefers the one in its own folder)
        pac = os.path.join(RAIZ, 'Instalador.exe')
        with open(os.path.join(dest, 'instalador_origem.txt'), 'w', encoding='utf-8') as f:
            f.write(pac if os.path.exists(pac) else sys.executable)
    try:
        os.makedirs(APPDATA_JOGO, exist_ok=True)
        with open(os.path.join(APPDATA_JOGO, 'pasta_instalada.txt'), 'w', encoding='utf-8') as f:
            f.write(os.path.abspath(dest) + '\n')
    except OSError:
        pass
    # (21/11) the desktop shortcut is an extra: a failure there (PowerShell blocked / not found) only warns
    try:
        atalho_area_de_trabalho(dest, log)
    except Exception as e:
        log(T(f'Aviso: não consegui criar o atalho na Área de Trabalho ({e}). Abra o jogo pelo "Pokemon Alola PC.exe" na pasta instalada.',
               f'Warning: could not create the desktop shortcut ({e}). Open the game with "Pokemon Alola PC.exe" in the install folder.'))


def instalar(rom, dest, log, progresso, so_jogo=False):
    """log(texto), progresso(etapa 0..1 geral, texto da etapa). so_jogo (09/12, RecompLauncher): only the game (cxi)
    and its native code in dest - the program, the launcher, the lists and the icons stay in the package"""
    t0 = time.time()
    info = conferir_rom(rom)
    gb = f'{info["tamanho"] / 2**30:.2f}'
    log(T(f'ROM: {info["nome"]} ({gb} GB da parte principal)', f'ROM: {info["nome"]} ({gb} GB main part)'))
    os.makedirs(dest, exist_ok=True)
    _limpa_sobras(dest)
    livre = shutil.disk_usage(dest).free / 2**30
    if livre < PRECISA_GB:
        raise Erro(T(f'Espaço livre insuficiente: {livre:.1f} GB (precisa de {PRECISA_GB:.0f} GB).', f'Not enough free space: {livre:.1f} GB (needs {PRECISA_GB:.0f} GB).'))
    _confere_livre(dest)
    if not achar_gcc():
        raise Erro(T('Não achei o compilador (pasta "compilador" ao lado do instalador). Baixe o pacote de novo '
                     'e extraia tudo antes de abrir o Instalador.exe.',
                     'Could not find the compiler (the "compilador" folder next to the installer). Download the package again '
                     'and extract everything before opening Instalador.exe.'))
    log(T('Compilador: ', 'Compiler: ') + achar_gcc())

    # 1. the game: the main partition of the ROM, as a 3DS installs it (an NCCH / .cxi)
    jogo = os.path.join(dest, 'jogo')
    os.makedirs(jogo, exist_ok=True)
    cxi = os.path.join(jogo, info['cxi'])
    cxi_novo = cxi + '.parcial.' + RUN
    total = info['tamanho']
    fim_jogo = 0.40 if so_jogo else 0.36
    with open(rom, 'rb') as src, open(cxi_novo, 'wb') as out:
        src.seek(info['offset'])
        done = 0
        while done < total:
            ver_cancelado()
            b = src.read(min(16 << 20, total - done))
            if not b:
                raise Erro(T('A ROM terminou antes do esperado.', 'The ROM ended earlier than expected.'))
            out.write(b)
            done += len(b)
            progresso(fim_jogo * done / total, T(f'Copiando o jogo: {done / 2**30:.2f} de {total / 2**30:.2f} GB', f'Copying the game: {done / 2**30:.2f} of {total / 2**30:.2f} GB'))
    log(T('Jogo copiado.', 'Game copied.'))   # (published only at the end, with the native code)

    # 2-4. (10/12, v0.6, Astra I4) the code is read from that same copy, not from the ROM again
    dll_nova = _gerar_nativo(cxi_novo, info, dest, progresso, fim_jogo + 0.01, 0.95 if so_jogo else 0.86)
    log(T('Biblioteca nativa compilada: ', 'Native library compiled: ') + info['dll'])
    ver_cancelado()
    progresso(0.96 if so_jogo else 0.87, T('Colocando o jogo no lugar...', 'Putting the game in place...'))
    _sem_volta(log)   # (v0.7, Astra I05) from here the install finishes whole
    _publicar(((cxi_novo, cxi), (dll_nova, os.path.join(dest, info['dll']))))

    if so_jogo:
        progresso(1.0, T('Pronto!', 'Done!'))
        log(T(f'{info["nome"]} pronto em {(time.time() - t0) / 60:.1f} min.', f'{info["nome"]} ready in {(time.time() - t0) / 60:.1f} min.'))
        return info

    _grava_marca_jogo(dest, info, os.path.join(dest, info['dll']))   # (v0.6) what built this native code
    # 5. the program (shared by the four games): the launcher, the exe, the lists, the icons, the compiler
    copiar_programa(dest, log, progresso, 0.88, 0.98)
    # (20/11) the games are opened by the launcher only: a .bat left by an older install goes away
    try:
        os.remove(os.path.join(dest, f'Jogar Pokemon {info["nome"].replace("Pokémon ", "")}.bat'))
    except OSError:
        pass
    _depois_de_instalar(dest, log)
    with open(os.path.join(dest, 'instalacao.txt'), 'a', encoding='utf-8') as f:
        f.write(f'{info["nome"]} PC (recompilation test): installed on {time.strftime("%d/%m/%Y %H:%M")}\n'
                f'  jogo: jogo\\{info["cxi"]} ({total / 2**30:.2f} GB) | nativo: {info["dll"]} | open with the launcher (Pokemon Alola PC.exe)\n')
    progresso(1.0, T('Pronto!', 'Done!'))
    log(T(f'Instalação concluída em {(time.time() - t0) / 60:.1f} min. Para jogar: abra o "Pokemon Alola PC" (atalho na Área de Trabalho) e escolha {info["nome"]}.',
           f'Installation finished in {(time.time() - t0) / 60:.1f} min. To play: open "Pokemon Alola PC" (desktop shortcut) and choose {info["nome"]}.'))


# ---- (10/12, v0.6) an install that is already there: found by itself, updated without the ROM
def instalacao_em(d):
    """{'versao': (0, 5, 0, 0) | None, 'jogos': [info of each game whose .cxi is there]} or None (not an install)"""
    if not d or not os.path.isdir(os.path.join(d, 'jogo')):
        return None
    if not (os.path.isfile(os.path.join(d, EXE)) or os.path.isfile(os.path.join(d, LAUNCHER))):
        return None
    jogos = []
    for pid, g in GAMES.items():
        c = os.path.join(d, 'jogo', g['cxi'])
        if os.path.isfile(c):
            jogos.append(dict(g, program_id=pid, tamanho=os.path.getsize(c)))
    if not jogos:
        return None
    return {'versao': versao_exe(os.path.join(d, EXE)), 'jogos': jogos}


def _atalho_alvo():
    """the folder the desktop shortcut "Pokemon Alola PC" points to (installs older than 0.6 left only that)"""
    ps = ('$d=[Environment]::GetFolderPath("Desktop"); $l=Join-Path $d "Pokemon Alola PC.lnk"; '
          'if (Test-Path $l) { (New-Object -ComObject WScript.Shell).CreateShortcut($l).TargetPath }')
    psexe = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe')
    try:
        r = subprocess.run([psexe if os.path.exists(psexe) else 'powershell', '-NoProfile', '-NonInteractive', '-Command', ps], stdin=subprocess.DEVNULL,
                           capture_output=True, text=True, timeout=10, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        alvo = r.stdout.strip()
        return os.path.dirname(alvo) if alvo else None
    except Exception:
        return None


def achar_instalacao(com_atalho=True):
    """the install this installer updates, without asking: the folder it was installed to last time, the desktop
    shortcut's folder, the default folder"""
    cands = []
    try:
        with open(os.path.join(APPDATA_JOGO, 'pasta_instalada.txt'), encoding='utf-8') as f:
            cands.append(f.readline().strip())
    except OSError:
        pass
    cands.append(os.path.join(os.path.expanduser('~'), 'Pokemon Alola PC'))
    for c in cands:
        if instalacao_em(c):
            return c
    if com_atalho:
        c = _atalho_alvo()
        if c and instalacao_em(c):
            return c
    return None


def _nativo_desatualizado(dest, info):
    """this game's DLL is missing / broken, or was built by another translator (montado_<jogo>.txt). No mark = an
    install older than 0.6, built by the translator that is still current (GERADOR_VERSAO 1)"""
    dll = os.path.join(dest, info['dll'])
    if not _dll_valida(dll):   # (v0.7, Astra R01) a real x64 DLL, not just "MZ"
        return True
    if os.environ.get('INSTALADOR_FORCAR_NATIVO'):   # (test aid)
        return True
    if not os.path.exists(_marca(dest, info)):
        # (v0.7, Astra R06) no mark = built before 0.6, by generator 1 - current ONLY while the generator is still 1;
        # once it changes, such a DLL is rebuilt (before: a missing mark always meant "current")
        return GERADOR_VERSAO != '1'
    return not _marca_confere(dest, info, dll)


def atualizar(dest, log, progresso):
    """the install in dest goes to this package's version: saves backed up, program swapped, and each game's native
    code built again (from its own .cxi, no ROM) only when the translator changed or it is missing"""
    t0 = time.time()
    inst = instalacao_em(dest)
    if not inst:
        raise Erro(T('Não achei uma instalação do Alola PC nesta pasta.', 'No Alola PC install was found in this folder.'))
    v_pac = versao_exe(os.path.join(prog_dir(), EXE))
    jogos = ', '.join(j['nome'] for j in inst['jogos']) + '.'
    log(T(f'Instalação encontrada: versão {versao_txt(inst["versao"])}, com {jogos}', f'Install found: version {versao_txt(inst["versao"])}, with {jogos}'))
    mesma = _mesma_pasta(prog_dir(), dest)
    # (v0.7, Astra J05) an older package never rebuilds the DLLs of a newer install, nor writes "Updated to": refused
    # before anything (the window greys the button; Enter, the timer and the command line arrive here)
    if not mesma and _pacote_mais_velho(dest):
        raise Erro(T(f'Esta pasta já tem uma versão mais nova ({versao_txt(inst["versao"])}) que este pacote ({versao_txt(v_pac)}). Nada foi mudado.',
                     f'This folder already has a newer version ({versao_txt(inst["versao"])}) than this package ({versao_txt(v_pac)}). Nothing was changed.'))
    _limpa_sobras(dest)
    _confere_livre(dest)
    refazer = [j for j in inst['jogos'] if _nativo_desatualizado(dest, j)]
    faltam = None
    if mesma:
        # (v0.7, Astra J06) run from the install's own folder: the program cannot repair itself from itself. What is
        # missing is said (by name); the saves are backed up before a DLL is rebuilt
        try:
            _confere_pacote()
        except Erro as e:
            faltam = str(e)
            log(T('Não dá para repor o programa a partir da própria pasta: ', "The program can't be repaired from its own folder: ") + faltam)
            log(T('Baixe o pacote desta versão e rode o Instalador.exe dele para repor.', "Download this version's package and run its Instalador.exe to repair it."))
        if refazer:
            _backup_saves(log)
    # (v0.7, Astra I06) every new DLL is made BEFORE anything of the install changes, with the space for all of them
    # checked up front (2 GB for the compilation + each new DLL kept until the end); then the program and all the DLLs
    # go in together. Before: the program went in first and each DLL after it, so a failure on the second game left a
    # new program with one new DLL and the other old
    if refazer:
        precisa = 2 + 0.15 * len(refazer)
        livre = shutil.disk_usage(dest).free / 2**30
        if livre < precisa:
            raise Erro(T(f'Espaço livre insuficiente para recompilar: {livre:.1f} GB (precisa de {precisa:.1f} GB). Nada foi mudado.',
                         f'Not enough free space to rebuild: {livre:.1f} GB (needs {precisa:.1f} GB). Nothing was changed.'))
    novas = []
    for n, info in enumerate(refazer):
        log(T(f'Recompilando o código nativo do {info["nome"]} (a partir do jogo instalado)...',
              f'Rebuilding the native code of {info["nome"]} (from the installed game)...'))
        a = 0.7 * n / len(refazer)
        b = 0.7 * (n + 1) / len(refazer)
        novas.append((info, _gerar_nativo(os.path.join(dest, 'jogo', info['cxi']), info, dest, progresso, a, b - 0.01)))
        ver_cancelado()
    copiou = copiar_programa(dest, log, progresso, 0.7 if refazer else 0.0, 0.95)
    if novas:
        _sem_volta(log)   # (Astra I05) the program is in: its DLLs go in too
        # (the old marks stay until the new DLLs are in: a publish cut short leaves old pairs marked as old, so the next
        # update builds them again - a missing mark would mean "current")
        _publicar(tuple((dll, os.path.join(dest, info['dll'])) for info, dll in novas))
        for info, _ in novas:
            _grava_marca_jogo(dest, info, os.path.join(dest, info['dll']))
            log(T(f'{info["nome"]}: código nativo novo.', f'{info["nome"]}: new native code.'))
    for info in inst['jogos']:   # installs older than 0.6: the mark of what built them (only for a valid DLL - R01)
        if not os.path.exists(_marca(dest, info)) and _dll_valida(os.path.join(dest, info['dll'])):
            _grava_marca_jogo(dest, info, os.path.join(dest, info['dll']))
    _depois_de_instalar(dest, log)
    with open(os.path.join(dest, 'instalacao.txt'), 'a', encoding='utf-8') as f:
        # (Astra J05/J06) the version really there: "Updated to" only when this package's program went in
        if copiou:
            f.write(f'Updated to {versao_txt(v_pac)} on {time.strftime("%d/%m/%Y %H:%M")} (from {versao_txt(inst["versao"])})\n')
        else:
            f.write(f'Checked on {time.strftime("%d/%m/%Y %H:%M")} (version {versao_txt(inst["versao"])} kept' +
                    (f', native code rebuilt: {", ".join(i["nome"] for i, _ in novas)}' if novas else '') + ')\n')
    if faltam:
        raise Erro(T('O código nativo foi conferido, mas faltam arquivos do programa que só o pacote repõe:',
                     'The native code was checked, but program files are missing that only the package can restore:') + '\n' + faltam)
    progresso(1.0, T('Pronto!', 'Done!'))
    log(T(f'Atualização concluída em {(time.time() - t0) / 60:.1f} min. Os saves continuam.',
          f'Update finished in {(time.time() - t0) / 60:.1f} min. Your saves stay.'))


# ---- (v0.7) game updates: the Ultra Moon 1.2 update (.cia, the player's own). The update goes into the game's data
# folder (NAND/SD, by the game's own exe: --instalar-cia) and gets native code of its own (<dll>_v12.dll, translated from
# the update's code); the exe picks the DLL whose code fingerprint matches the code running. Order (Astra, 07/12): the
# new DLL is made FIRST, in a temporary; only then the update is installed and the DLL put in place - cut in the
# middle, the game still runs (the JIT, with the update installed and no 1.2 DLL) and the installer can simply run again
ATUALIZACOES = {
    0x0004000E001B5100: {'nome': 'Pokémon Ultra Moon', 'base': 0x00040000001B5100, 'cxi': 'momiji.cxi',
                         'dll': 'momiji_nativo_v12.dll', 'suf': '_ultramoon_v12', 'extras': 'extras_ultramoon_12.txt',
                         'versao': 2080, 'versao_txt': '1.2'},
    # (11/12) Ultra Sun 1.2: entries straight from the Solstice map (CC0), which is of this very version
    0x0004000E001B5000: {'nome': 'Pokémon Ultra Sun', 'base': 0x00040000001B5000, 'cxi': 'ultrasun.cxi',
                         'dll': 'nativo_ultrasun_v12.dll', 'suf': '_ultrasun_v12', 'extras': 'extras_ultrasun_12.txt',
                         'versao': 2080, 'versao_txt': '1.2'},
    # (11/12) Moon 1.2: the 1.0 entries (extras_sunmoon.txt) found again in the 1.2 code by their bytes (B/BL masked)
    0x0004000E00175E00: {'nome': 'Pokémon Moon', 'base': 0x0004000000175E00, 'cxi': 'moon.cxi',
                         'dll': 'nativo_moon_v12.dll', 'suf': '_moon_v12', 'extras': 'extras_moon_12.txt',
                         'versao': 2112, 'versao_txt': '1.2'},
    # (11/12) Sun 1.2: its code is the Moon 1.2's but for 70 bytes (same size); the Moon 1.2 entries whose first bytes
    # are the same in the Sun 1.2 (87 left out, emulated). Version: 2112 like the Moon's; 2048 = the same update rebuilt
    # by a decryption tool (makerom writes another title version; the exheader still says remaster 2)
    0x0004000E00164800: {'nome': 'Pokémon Sun', 'base': 0x0004000000164800, 'cxi': 'sun.cxi',
                         'dll': 'nativo_sun_v12.dll', 'suf': '_sun_v12', 'extras': 'extras_sun_12.txt',
                         'versao': 2112, 'versoes': (2112, 2048), 'versao_txt': '1.2'},
}


def ler_cia(path):
    """(program id, title version) of a CIA, or Erro when it is not an update this port supports"""
    with open(path, 'rb') as f:
        h = f.read(0x40)
        if len(h) < 0x20:
            raise Erro(T('Esse arquivo não é um .cia de 3DS.', 'That file is not a 3DS .cia.'))
        hsize, _t, _v, cert, tik, tmd = struct.unpack_from('<IHHIII', h, 0)
        al = lambda x: (x + 63) & ~63
        f.seek(al(hsize) + al(cert) + al(tik))
        t = f.read(0x400)
        sig = struct.unpack('>I', t[:4])[0] if len(t) >= 4 else 0
        corpo = {0x10003: 0x240, 0x10004: 0x140, 0x10005: 0x80}.get(sig)
        versao = struct.unpack('>H', t[corpo + 0x9C:corpo + 0x9E])[0] if corpo and len(t) >= corpo + 0x9E else None
        f.seek(al(hsize) + al(cert) + al(tik) + al(tmd))
        n = f.read(0x200)
    if len(n) < 0x200 or n[0x100:0x104] != b'NCCH':
        raise Erro(T('Esse arquivo não é um .cia de 3DS (ou está criptografado).', 'That file is not a 3DS .cia (or it is encrypted).'))
    pid = struct.unpack_from('<Q', n, 0x118)[0]
    if pid not in ATUALIZACOES:
        raise Erro(T(f'Esse .cia não é uma atualização suportada (programa {pid:016X}). Por enquanto: a 1.2 do Ultra Moon, do Ultra Sun, do Sun e do Moon.',
                     f'That .cia is not a supported update (program {pid:016X}). For now: the Ultra Moon, Ultra Sun, Sun and Moon 1.2.'))
    if not n[0x18F] & 4:
        raise Erro(T('Essa atualização está criptografada. Use a sua cópia descriptografada.', 'That update is encrypted. Use your decrypted copy.'))
    info = ATUALIZACOES[pid]
    if versao is not None and versao not in info.get('versoes', (info['versao'],)):
        raise Erro(T(f'Essa é outra versão da atualização (v{versao}); o porte suporta a {info["versao_txt"]} (v{info["versao"]}).',
                     f'That is another version of the update (v{versao}); the port supports {info["versao_txt"]} (v{info["versao"]}).'))
    return pid, versao


def _exe_aceita_cia(exe):
    """the game's exe of that folder knows --instalar-cia (0.7+): an older one would OPEN the game instead"""
    try:
        with open(exe, 'rb') as f:
            return '--instalar-cia'.encode('utf-16-le') in f.read()
    except OSError:
        return False


def instalar_atualizacao(cia, dest, log, progresso, dados_build=None, env_extra=None):
    """the update in `cia` for the game installed in `dest` (its jogo\\<cxi>, its exe). dados_build (RecompLauncher): the
    folder with the built game and where the 1.2 DLL goes (else dest); env_extra: RECOMPLAUNCHER_DATA for the exe"""
    t0 = time.time()
    pid, versao = ler_cia(cia)
    upd = dict(ATUALIZACOES[pid], program_id=pid, tamanho=os.path.getsize(cia))
    log(T(f'Atualização: {upd["nome"]} {upd["versao_txt"]}', f'Update: {upd["nome"]} {upd["versao_txt"]}'))
    pasta = dados_build or dest
    if not os.path.isfile(os.path.join(pasta, 'jogo', upd['cxi'])):
        raise Erro(T(f'Instale primeiro o {upd["nome"]} (a ROM do jogo); depois, a atualização.',
                     f'Install {upd["nome"]} first (the game ROM); then the update.'))
    exe = os.path.join(dest, EXE)
    if not _exe_aceita_cia(exe):
        raise Erro(T('O programa desta pasta é antigo demais para instalar a atualização: atualize o Alola PC primeiro.',
                     'The program in this folder is too old to install the update: update Alola PC first.'))
    _limpa_sobras(pasta)
    livre = shutil.disk_usage(pasta).free / 2**30
    if livre < 3:
        raise Erro(T(f'Espaço livre insuficiente: {livre:.1f} GB (precisa de 3 GB).', f'Not enough free space: {livre:.1f} GB (needs 3 GB).'))
    if not dados_build:
        _confere_livre(dest)
    # 1. the update's native code, in a temporary next to the final one (nothing of the install is touched yet)
    dll_nova = _gerar_nativo(cia, upd, pasta, progresso, 0.0, 0.88)
    ver_cancelado()
    # 2. the update into the game's data folder, by the game's own exe (from here on nothing is cut short)
    _sem_volta(log)   # (v0.7, Astra I05)
    progresso(0.90, T('Instalando a atualização no jogo...', 'Installing the update into the game...'))
    env = dict(os.environ, **(env_extra or {}))
    r = subprocess.run([exe, '--instalar-cia', cia], cwd=dest, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                       text=True, errors='replace', creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0), timeout=900)
    if r.returncode:
        try:
            os.remove(dll_nova)
        except OSError:
            pass
        raise Erro(T(f'A instalação da atualização falhou (código {r.returncode}).', f'Installing the update failed (code {r.returncode}).') +
                   '\n' + (r.stdout + r.stderr)[-800:])
    # 3. the 1.2 DLL in place, and the mark of what built it
    progresso(0.97, T('Colocando o código nativo da atualização no lugar...', "Putting the update's native code in place..."))
    _publicar(((dll_nova, os.path.join(pasta, upd['dll'])),))
    _grava_marca_jogo(pasta, upd, os.path.join(pasta, upd['dll']))
    progresso(1.0, T('Pronto!', 'Done!'))
    log(T(f'{upd["nome"]} {upd["versao_txt"]} instalada em {(time.time() - t0) / 60:.1f} min. Os saves continuam.',
          f'{upd["nome"]} {upd["versao_txt"]} installed in {(time.time() - t0) / 60:.1f} min. Your saves stay.'))
    return upd


def atalho_area_de_trabalho(dest, log):
    """'Pokemon Alola PC' on the desktop, pointing at the launcher"""
    launcher = os.path.join(dest, 'Pokemon Alola PC.exe')
    if not os.path.exists(launcher) or os.environ.get('INSTALADOR_SEM_ATALHO'):
        return
    ps = ('$d=[Environment]::GetFolderPath("Desktop"); $l=Join-Path $d "Pokemon Alola PC.lnk"; '
          '$s=(New-Object -ComObject WScript.Shell).CreateShortcut($l); $s.TargetPath=$env:ALVO; '
          '$s.WorkingDirectory=$env:PASTA; $s.Save()')
    env = dict(os.environ, ALVO=launcher, PASTA=dest)
    psexe = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe')
    if not os.path.exists(psexe):
        psexe = 'powershell'
    r = subprocess.run([psexe, '-NoProfile', '-NonInteractive', '-Command', ps], env=env, capture_output=True, stdin=subprocess.DEVNULL,
                       text=True, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    log(T('Atalho "Pokemon Alola PC" criado na Área de Trabalho.', '"Pokemon Alola PC" shortcut created on the desktop.') if r.returncode == 0
        else T('Não consegui criar o atalho na Área de Trabalho.', 'Could not create the desktop shortcut.'))


def limpar(dest):
    """after a failed install: what THIS run created (its half copy, its build folder, its new DLL) goes away -
    (04/12, Astra 6ª #29) never other files of the folder"""
    for p in (os.path.join(dest, 'compilacao_' + RUN),):
        shutil.rmtree(p, ignore_errors=True)
    jogo = os.path.join(dest, 'jogo')
    try:
        nomes = [os.path.join(jogo, f) for f in os.listdir(jogo)] if os.path.isdir(jogo) else []
        nomes += [os.path.join(dest, f) for f in os.listdir(dest)] if os.path.isdir(dest) else []
    except OSError:
        nomes = []
    for p in nomes:
        if p.endswith('.parcial.' + RUN) or p.endswith('.nova.' + RUN):
            try:
                os.remove(p)
            except OSError:
                pass
    # (v0.6) new program files staged but never swapped (no swap mark: nothing of the folder's program was touched)
    if not os.path.exists(os.path.join(dest, MARCA)):
        shutil.rmtree(os.path.join(dest, NOVA), ignore_errors=True)


def instalar_seguro(rom, dest, log, progresso, so_jogo=False, funcao=None):
    """instalar() (or funcao(dest, log, progresso), v0.6: atualizar) with messages a person understands (no traceback)
    and the leftovers cleaned on failure"""
    # (v0.7, Astra I04) the folder's lock for the WHOLE operation (before: only around the program's swap - the
    # leftovers' cleaning, the game's copy and its publishing ran outside it, and a second installer on the same folder
    # could clean the first one's work). Another one on this folder (or the launcher updating it) is refused at once
    trava = Trava(dest)
    try:
        return _instalar_seguro(rom, dest, log, progresso, so_jogo, funcao)
    finally:
        trava.soltar()


def _instalar_seguro(rom, dest, log, progresso, so_jogo, funcao):
    try:
        if funcao:
            return funcao(dest, log, progresso)
        return instalar(rom, dest, log, progresso, so_jogo)
    except Erro:
        limpar(dest)
        raise
    except FileNotFoundError as e:
        limpar(dest)
        raise Erro(T('Não achei o arquivo: ', 'File not found: ') + str(e.filename))
    except PermissionError as e:
        limpar(dest)
        raise Erro(T(f'Sem permissão para usar "{e.filename}". Se o jogo ou o launcher estiver aberto, feche e tente de novo; '
                   'se não, escolha outra pasta (por exemplo, dentro de Documentos).',
                   f'No permission to use "{e.filename}". If the game or the launcher is open, close it and try again; '
                   'otherwise choose another folder (for example, inside Documents).'))
    except OSError as e:
        limpar(dest)
        raise Erro(T('Erro ao ler ou gravar arquivos: ', 'Error reading or writing files: ') + str(e))


# ------------------------------------------------------------------ window
def janela():
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    root = tk.Tk()
    root.title(T('Instalador — Pokémon Alola PC (teste)', 'Installer — Pokémon Alola PC (test)'))
    root.geometry('640x580')
    root.configure(bg='#1b1530')
    try:
        root.iconbitmap(os.path.join(RAIZ, 'porte_recomp', 'PokemonUM.ico'))
    except Exception:
        pass
    st = ttk.Style()
    st.theme_use('clam')
    st.configure('TLabel', background='#1b1530', foreground='#f2eefc', font=('Segoe UI', 10))
    st.configure('T.TLabel', font=('Segoe UI Semibold', 16), foreground='#f5b13d')
    st.configure('D.TLabel', foreground='#b8add6', font=('Segoe UI', 9))
    st.configure('TButton', font=('Segoe UI', 10), padding=6)
    st.configure('Horizontal.TProgressbar', troughcolor='#2b2347', background='#f5b13d', thickness=14)

    q = queue.Queue()
    rom_v = tk.StringVar()
    padrao = os.path.join(os.path.expanduser('~'), 'Pokemon Alola PC') if CONGELADO else os.path.join(RAIZ, 'instalado')
    # (10/12, v0.6) an install that is already on this PC comes chosen (then the button updates it, no ROM needed)
    achada = achar_instalacao(com_atalho=False) if CONGELADO else None
    dest_v = tk.StringVar(value=achada or padrao)
    # (04/12, Astra 6ª #32) opened by the launcher's "Install game...": its folder comes already chosen
    if '--pasta' in sys.argv[1:-1]:
        dest_v.set(sys.argv[sys.argv.index('--pasta') + 1])
    destino_trabalho = [None]   # (Astra 6ª #29) the folder of the run in progress, not what the field says now
    etapa_v = tk.StringVar(value='')
    estado_v = tk.StringVar(value='')
    auto = bool(os.environ.get('INSTALADOR_AUTO'))   # (test aid: starts by itself, answers Yes, writes the result)

    ttk.Label(root, text='Pokémon Sun · Moon · Ultra Sun · Ultra Moon PC', style='T.TLabel').pack(anchor='w', padx=20, pady=(18, 0))
    ttk.Label(root, text=T('Instala o jogo a partir da sua ROM (uma vez só) e compila o código nativo neste PC.\n'
                         'Nada do jogo vem com o porte. Depois de instalado, a ROM não é mais necessária.',
                         'Installs the game from your ROM (only once) and compiles the native code on this PC.\n'
                         'Nothing from the game comes with the port. Once installed, the ROM is no longer needed.'),
              style='D.TLabel', justify='left').pack(anchor='w', padx=20, pady=(2, 14))

    def linha(rot, var, cmd):
        fr = tk.Frame(root, bg='#1b1530')
        fr.pack(fill='x', padx=20, pady=4)
        ttk.Label(fr, text=rot, width=18).pack(side='left')
        tk.Entry(fr, textvariable=var, bg='#2b2347', fg='#f2eefc', insertbackground='#f2eefc', relief='flat',
                 font=('Segoe UI', 9)).pack(side='left', fill='x', expand=True, ipady=4)
        ttk.Button(fr, text=T('Escolher...', 'Browse...'), command=cmd).pack(side='left', padx=(6, 0))

    def escolher_rom():
        p = filedialog.askopenfilename(title=T('Escolha a sua ROM de Pokémon Sun, Moon, Ultra Sun ou Ultra Moon (descriptografada)',
                                               'Choose your Pokémon Sun, Moon, Ultra Sun or Ultra Moon ROM (decrypted)'),
                                       filetypes=[(T('ROM de 3DS', '3DS ROM'), '*.3ds *.cci'), (T('Todos os arquivos', 'All files'), '*.*')])
        if p:
            rom_v.set(os.path.normpath(p))

    def escolher_dest():
        p = filedialog.askdirectory(title=T('Onde instalar', 'Where to install'))
        if p:
            p = os.path.normpath(p)
            # (v0.6) a folder that is an install keeps its name (it may be called anything)
            dest_v.set(p if os.path.basename(p).lower() == 'pokemon alola pc' or instalacao_em(p)
                       else os.path.join(p, 'Pokemon Alola PC'))

    linha(T('ROM do jogo', 'Game ROM'), rom_v, escolher_rom)
    linha(T('Instalar em', 'Install to'), dest_v, escolher_dest)
    estado = tk.Label(root, textvariable=estado_v, bg='#1b1530', fg='#f5b13d', font=('Segoe UI Semibold', 10),
                      justify='left', anchor='w', wraplength=600)
    estado.pack(fill='x', padx=20, pady=(6, 0))
    info = ttk.Label(root, text=T(f'Precisa de cerca de {PRECISA_GB:.0f} GB livres durante a instalação (3,6 GB depois).',
                            f'Needs about {PRECISA_GB:.0f} GB free during the installation (3.6 GB afterwards).'),
                     style='D.TLabel')
    info.pack(anchor='w', padx=20, pady=(4, 10))

    barra = ttk.Progressbar(root, maximum=1000, style='Horizontal.TProgressbar')
    barra.pack(fill='x', padx=20)
    ttk.Label(root, textvariable=etapa_v).pack(anchor='w', padx=20, pady=(6, 4))
    caixa = tk.Text(root, height=9, bg='#120e22', fg='#cfc6ea', relief='flat', font=('Consolas', 9), state='disabled')
    caixa.pack(fill='both', expand=True, padx=20, pady=(0, 10))
    botoes = tk.Frame(root, bg='#1b1530')
    botoes.pack(fill='x', padx=20, pady=(0, 16))
    b_inst = ttk.Button(botoes, text=T('Instalar', 'Install'))
    b_inst.pack(side='right')
    b_jogar = ttk.Button(botoes, text=T('Abrir o jogo', 'Open the game'), state='disabled')
    b_jogar.pack(side='right', padx=8)
    rodando = [False]
    trabalhador = [None]
    v_pac = versao_exe(os.path.join(prog_dir(), EXE))

    def modo():
        """(v0.6) 'atualizar' when the folder is an install and no ROM was chosen (a ROM adds that game)"""
        return 'atualizar' if not rom_v.get().strip() and instalacao_em(dest_v.get().strip()) else 'instalar'

    def refaz_estado(*_):
        if rodando[0]:
            return
        d = dest_v.get().strip()
        inst = instalacao_em(d)
        if not inst:
            estado_v.set('')
            b_inst.configure(text=T('Instalar', 'Install'))
            return
        nomes = ', '.join(j['nome'].replace('Pokémon ', '') for j in inst['jogos'])
        vi = inst['versao']
        if vi and v_pac and vi > v_pac:
            txt = T(f'Esta pasta já tem uma versão mais nova ({versao_txt(vi)}, com {nomes}) que este pacote ({versao_txt(v_pac)}).',
                    f'This folder already has a newer version ({versao_txt(vi)}, with {nomes}) than this package ({versao_txt(v_pac)}).')
        elif vi and v_pac and vi == v_pac:
            txt = T(f'Esta pasta já está na versão {versao_txt(vi)} ({nomes}). "Atualizar" confere e repara a instalação.',
                    f'This folder is already on version {versao_txt(vi)} ({nomes}). "Update" checks and repairs the install.')
        else:
            txt = T(f'Encontrei o Alola PC {versao_txt(vi)} nesta pasta ({nomes}). Clique em Atualizar para ir para a '
                    f'{versao_txt(v_pac)}: a ROM não é necessária e os saves continuam.',
                    f'Found Alola PC {versao_txt(vi)} in this folder ({nomes}). Click Update to go to {versao_txt(v_pac)}: '
                    'the ROM is not needed and your saves stay.')
        if rom_v.get().strip():
            txt += T(' Com a ROM escolhida, o jogo dela é adicionado (e o programa atualizado).',
                     " With the ROM chosen, its game is added (and the program updated).")
        estado_v.set(txt)
        b_inst.configure(text=T('Atualizar', 'Update') if modo() == 'atualizar' else T('Instalar', 'Install'))

    dest_v.trace_add('write', refaz_estado)
    rom_v.trace_add('write', refaz_estado)
    refaz_estado()

    if CONGELADO and not achada and '--pasta' not in sys.argv:   # older installs: only the desktop shortcut knows where
        def pelo_atalho():
            c = _atalho_alvo()
            if c and instalacao_em(c):
                q.put(('achada', c))
        threading.Thread(target=pelo_atalho, daemon=True).start()

    def escrever(t):
        caixa.configure(state='normal')
        caixa.insert('end', t + '\n')
        caixa.see('end')
        caixa.configure(state='disabled')

    def trabalho(rom, dest, funcao):
        try:
            instalar_seguro(rom, dest, lambda t: q.put(('log', t)), lambda p, t: q.put(('prog', p, t)), funcao=funcao)
            q.put(('fim', dest))
        except Cancelado as e:
            q.put(('cancelado', str(e)))
        except Erro as e:
            q.put(('erro', str(e)))
        except Exception:
            q.put(('erro', T('Erro inesperado:\n', 'Unexpected error:\n') + traceback.format_exc()[-1500:]))

    def iniciar():
        funcao = atualizar if modo() == 'atualizar' else None
        if not funcao:
            if not rom_v.get():
                messagebox.showwarning(T('Instalador', 'Installer'), T('Escolha a ROM primeiro.', 'Choose the ROM first.'))
                return
            try:
                conferir_rom(rom_v.get())
            except (Erro, OSError) as e:
                messagebox.showerror(T('Instalador', 'Installer'), str(e))
                return
        b_inst.configure(state='disabled')
        rodando[0] = True
        destino_trabalho[0] = dest_v.get().strip()
        trabalhador[0] = threading.Thread(target=trabalho, args=(rom_v.get(), destino_trabalho[0], funcao), daemon=True)
        trabalhador[0].start()

    def abrir():   # the launcher (the four games); the port's exe if it is missing
        d = destino_trabalho[0] or dest_v.get()   # (Astra 6ª #29) where it was installed
        l = os.path.join(d, LAUNCHER)
        subprocess.Popen([l if os.path.exists(l) else os.path.join(d, EXE)], cwd=d)

    def fechar():
        if rodando[0]:
            if not (auto or messagebox.askyesno(T('Instalador', 'Installer'), T(
                    'A instalação ainda não terminou. Cancelar e fechar?\n'
                    '(o que esta instalação já copiou é apagado; o que já estava na pasta fica como estava)',
                    'The installation has not finished yet. Cancel and close?\n'
                    '(what this installation copied so far is deleted; what was already in the folder stays as it was)'))):
                return
            # (v0.6, Astra I1) the work stops and cleans up by itself; the window closes when it has
            parar_tudo()
            b_inst.configure(state='disabled')
            etapa_v.set(T('Cancelando…', 'Cancelling…'))
            fechar_pedido[0] = True
            return
        root.destroy()
    fechar_pedido = [False]
    root.protocol('WM_DELETE_WINDOW', fechar)
    b_inst.configure(command=iniciar)
    b_jogar.configure(command=abrir)

    def resultado(t):
        if os.environ.get('INSTALADOR_SAIDA'):
            with open(os.environ['INSTALADOR_SAIDA'], 'a', encoding='utf-8') as f:
                f.write(t + '\n')

    def bomba():
        try:
            while True:
                m = q.get_nowait()
                if m[0] == 'log':
                    escrever(m[1])
                    resultado('log ' + m[1])
                elif m[0] == 'prog':
                    barra['value'] = int(m[1] * 1000)
                    etapa_v.set(m[2])
                elif m[0] == 'achada':
                    if not rodando[0] and dest_v.get() == padrao:
                        dest_v.set(m[1])
                elif m[0] in ('fim', 'erro', 'cancelado'):
                    rodando[0] = False
                    resultado(m[0] + (' ' + m[1] if len(m) > 1 else ''))
                    if fechar_pedido[0] or auto:
                        root.destroy()
                        return
                if m[0] == 'fim':
                    escrever(T('Pronto! A ROM original já pode ser guardada ou apagada.', 'Done! The original ROM can now be stored away or deleted.'))
                    b_jogar.configure(state='normal')
                    b_inst.configure(state='normal')
                    refaz_estado()
                elif m[0] in ('erro', 'cancelado'):
                    escrever(T('ERRO: ', 'ERROR: ') + m[1])
                    etapa_v.set(T('A instalação não terminou.', 'The installation did not finish.'))
                    b_inst.configure(state='normal')
                    messagebox.showerror(T('Instalador', 'Installer'), m[1])
        except queue.Empty:
            pass
        root.after(100, bomba)

    bomba()
    if os.environ.get('INSTALADOR_TESTE'):   # test aid: build the window hidden, then close (nothing shown)
        root.withdraw()
        root.after(500, root.destroy)
    if auto:
        if os.environ.get('INSTALADOR_OCULTO'):
            root.withdraw()
        if os.environ.get('INSTALADOR_ROM'):
            rom_v.set(os.environ['INSTALADOR_ROM'])
        resultado('modo ' + modo() + ' | ' + estado_v.get())
        root.after(300, iniciar)
        if os.environ.get('INSTALADOR_FECHAR_MS'):   # (test aid: the close button in the middle of the work)
            root.after(300 + int(os.environ['INSTALADOR_FECHAR_MS']), fechar)
    root.mainloop()


# ------------------------------------------------------------------ RecompLauncher (09/12)
# Its setup step ("prepare" in recomplauncher.json): no window, nothing asked; "progress <0-1> <text>" lines on stdout
# (UTF-8); a wrong ROM -> "wrong-input <id> <reason>"; the reason of a failure printed LAST; exit 0 when it worked.
# Builds the game (jogo\<cxi>) and its native code in <data>\build, where the exe looks for them under RecompLauncher
# (jogos.h PastaMontada). It runs again after every release: a game already built by the same translator from the same
# ROM prints "progress 1 Already built" and builds nothing.
GERADOR_VERSAO = '2'   # (2 = 22/12/2026, the faster code) bump when what the translation makes changes (then a new release builds the games again)
ENTRADAS = {'rom-um': 0x00040000001B5100, 'rom-us': 0x00040000001B5000, 'rom-sun': 0x0004000000164800,
            'rom-moon': 0x0004000000175E00}


def _saida_utf8():
    """the Instalador.exe has no console (a window program): the launcher's pipe is reopened from the std handle"""
    if sys.stdout is None or getattr(sys.stdout, 'fileno', None) is None:
        try:
            import ctypes
            import msvcrt
            h = ctypes.windll.kernel32.GetStdHandle(-11)   # STD_OUTPUT_HANDLE
            if h in (0, -1, None):
                raise OSError
            sys.stdout = open(msvcrt.open_osfhandle(h, os.O_WRONLY), 'w', encoding='utf-8', buffering=1, closefd=False)
        except Exception:
            sys.stdout = open(os.devnull, 'w')
    else:
        try:
            sys.stdout.reconfigure(encoding='utf-8', line_buffering=True)
        except Exception:
            pass
    sys.stderr = sys.stdout


def _marca(dest, info):
    return os.path.join(dest, f'montado{info["suf"] or "_ultramoon"}.txt')


def _assinatura(info):
    return f'{GERADOR_VERSAO}|{info["program_id"]:016X}|{info["tamanho"]}'


def _dll_valida(p):
    """(v0.7, Astra R01) a real 64-bit Windows DLL (PE32+, x64, the DLL flag, 1 MB or more) - not just a file that
    starts with "MZ" (a file of "MZ" and zeros passed before)"""
    try:
        if os.path.getsize(p) < (1 << 20):
            return False
        with open(p, 'rb') as f:
            h = f.read(4096)
        if h[:2] != b'MZ':
            return False
        e = struct.unpack_from('<I', h, 0x3C)[0]
        if e + 0x1A > len(h) or h[e:e + 4] != b'PE\0\0':
            return False
        maquina, carac = struct.unpack_from('<H', h, e + 4)[0], struct.unpack_from('<H', h, e + 0x16)[0]
        return maquina == 0x8664 and struct.unpack_from('<H', h, e + 0x18)[0] == 0x20B and bool(carac & 0x2000)
    except (OSError, struct.error):
        return False


def _grava_marca_jogo(dest, info, dll):
    """what built this native code, (v0.7, Astra R01) tied to THAT DLL by its size; written whole (temporary + rename)"""
    marca = _marca(dest, info)
    with open(marca + '.tmp', 'w', encoding='utf-8') as f:
        f.write(f'{_assinatura(info)}|{os.path.getsize(dll)}\n')
        f.flush()
        os.fsync(f.fileno())
    os.replace(marca + '.tmp', marca)


def _marca_confere(dest, info, dll):
    """True = the mark says this translator built THIS game's code AND the DLL there is a valid one (of the size the
    mark recorded, when it has one - marks of 0.6 do not). False = missing, unreadable, other, or the DLL is not it"""
    try:
        with open(_marca(dest, info), encoding='utf-8', errors='replace') as f:   # (v0.6.1, Astra R07: unreadable = old)
            campos = f.read().strip().split('|')
    except OSError:
        return False
    if '|'.join(campos[:3]) != _assinatura(info) or not _dll_valida(dll):
        return False
    if len(campos) >= 4:
        try:
            return int(campos[3]) == os.path.getsize(dll)
        except (ValueError, OSError):
            return False
    return True


def preparar(argv):
    """the games (--rom-*), then (v0.7) the 1.2 updates (--upd-um=<cia>, --upd-us=<cia>) on top of the built games"""
    _saida_utf8()
    r = _preparar_jogos(argv)
    if r != 0:
        return r
    data = next((a[7:] for a in argv if a.startswith('--data=')), '') or os.environ.get('RECOMPLAUNCHER_DATA', '')
    dest = os.path.join(data, 'build')
    # (11/12) one input per update this port supports (the RecompLauncher's ids)
    for entrada, pid in (('upd-um', 0x0004000E001B5100), ('upd-us', 0x0004000E001B5000), ('upd-moon', 0x0004000E00175E00),
                         ('upd-sun', 0x0004000E00164800)):
        cia = next((a.split('=', 1)[1] for a in argv if a.startswith(f'--{entrada}=') and a.split('=', 1)[1].strip()), '')
        if not cia:
            continue
        upd = dict(ATUALIZACOES[pid], program_id=pid)
        # already built by this translator (the mark), its DLL there: nothing to do - the .cia is not even read (it may be gone)
        try:
            with open(_marca(dest, upd), encoding='utf-8', errors='replace') as f:
                campos = f.read().strip().split('|')
            feito = len(campos) >= 2 and campos[0] == GERADOR_VERSAO and campos[1] == f'{pid:016X}'
        except OSError:
            feito = False
        dll = os.path.join(dest, upd['dll'])
        if feito and _dll_valida(dll) and not os.environ.get('INSTALADOR_FORCAR_NATIVO'):   # (v0.7, Astra R01)
            print('progress 1 Already built', flush=True)
            continue
        if not os.path.isfile(cia) and _dll_valida(dll):
            # (22/12) only the translator changed and the .cia is gone: what is there still works (slower), so it stays
            print(T('O arquivo da atualização não está mais lá: fica o código nativo já montado.',
                    'The update file is no longer there: the native code already built stays.'), flush=True)
            print('progress 1 Already built', flush=True)
            continue
        if not os.path.isfile(cia):
            print(f'wrong-input {entrada} ' + T('Esse arquivo não existe mais. Escolha a atualização de novo.', 'That file is no longer there. Choose the update again.'), flush=True)
            return 1
        try:
            if ler_cia(cia)[0] != pid:
                raise Erro(T(f'Essa não é a atualização do {upd["nome"]}.', f'That is not the {upd["nome"]} update.'))
        except (Erro, OSError) as e:
            print(f'wrong-input {entrada} {e}', flush=True)
            return 1

        def prog(p, t):
            print(f'progress {p:.3f} {t}', flush=True)
        try:
            instalar_seguro(None, dest, lambda t: print(t, flush=True), prog,
                            funcao=lambda d, l, p, cia=cia: instalar_atualizacao(cia, prog_dir(), l, p, dados_build=d,
                                                                                 env_extra={'RECOMPLAUNCHER_DATA': data}))
        except Erro as e:
            print(T('A preparação da atualização não terminou:', 'The setup of the update did not finish:'), flush=True)
            print(str(e), flush=True)
            return 1
    return 0


def _preparar_jogos(argv):
    data = next((a[7:] for a in argv if a.startswith('--data=')), '') or os.environ.get('RECOMPLAUNCHER_DATA', '')
    # (v0.6.1, Astra R09) a game's input left empty is not a ROM: only the ones with a file
    roms = [(a[2:a.index('=')], a[a.index('=') + 1:]) for a in argv
            if a.startswith('--rom-') and '=' in a and a[2:a.index('=')] in ENTRADAS and a[a.index('=') + 1:].strip()]
    if not data:
        print(T('Falta a pasta de dados (--data).', 'The data folder is missing (--data).'))
        return 2
    dest = os.path.join(data, 'build')
    os.makedirs(dest, exist_ok=True)
    # (v0.7, Astra R04) ONE progress for the whole setup: the rebuilds of games already here and the new games share the
    # 0..1 range in the order they run, and it never goes back (before: each phase started again from 0)
    ult = [0.0, '']

    def progresso_global(i, n_tarefas):
        def prog(p, t):
            v = max(ult[0], (i + max(0.0, min(1.0, p))) / max(1, n_tarefas))
            if v - ult[0] >= 0.005 or t.split(':')[0] != ult[1] or p >= 1:
                ult[0], ult[1] = v, t.split(':')[0]
                print(f'progress {min(v, 0.999):.3f} {t}', flush=True)
        return prog

    # (10/12, v0.6) every game already built here is checked FIRST, from its own copy (build\jogo\<cxi>): up to date =
    # nothing to do and the ROM is not even looked at (a player who moved / deleted the ROM after the setup was asked to
    # pick it again at every release); built by another translator = rebuilt from that copy, no ROM, no 3.5 GB copy
    montados = [(pid, g) for pid, g in GAMES.items() if os.path.isfile(os.path.join(dest, 'jogo', g['cxi']))]
    refazer, prontos = [], set()
    for pid, g in montados:
        info = dict(g, program_id=pid, tamanho=os.path.getsize(os.path.join(dest, 'jogo', g['cxi'])))
        dll = os.path.join(dest, info['dll'])
        # (v0.7, Astra R01) the mark AND a real x64 DLL of the size the mark recorded (here a missing mark = a build cut
        # short: the mark is always written last)
        if _marca_confere(dest, info, dll) and not os.environ.get('INSTALADOR_FORCAR_NATIVO'):
            prontos.add(pid)
        else:
            refazer.append((info, dll))
    pedidas = {ENTRADAS[e] for e, _ in roms}
    novas = [(e, r) for e, r in roms if ENTRADAS[e] not in prontos and ENTRADAS[e] not in {i['program_id'] for i, _ in refazer}]
    # (v0.7, Astra R03) a ROM chosen for a game that is already set up is not used (the setup reuses the game it has, so a
    # player may delete the ROM): said, instead of silently ignored
    for e, _ in roms:
        if ENTRADAS[e] in prontos:
            print(T(f'{GAMES[ENTRADAS[e]]["nome"]} já está preparado: a ROM escolhida não foi usada (o jogo já copiado continua).',
                    f'{GAMES[ENTRADAS[e]]["nome"]} is already set up: the ROM chosen was not used (the game already copied stays).'), flush=True)
    n_tarefas = len(refazer) + len(novas)
    tarefa = 0
    falhas = []   # (v0.7, Astra R02) a game that fails does not stop the others: they are summed up at the end
    for info, dll in refazer:
        print(T(f'Recompilando o código nativo do {info["nome"]} (a partir do jogo já preparado)...',
                f'Rebuilding the native code of {info["nome"]} (from the game already set up)...'), flush=True)

        def refazer_um(d, log, progresso, info=info, dll=dll):
            dll_nova = _gerar_nativo(os.path.join(d, 'jogo', info['cxi']), info, d, progresso, 0.0, 0.98)
            _publicar(((dll_nova, dll),))
            _grava_marca_jogo(d, info, dll)
        try:
            instalar_seguro(None, dest, lambda t: print(t, flush=True), progresso_global(tarefa, n_tarefas), funcao=refazer_um)
            prontos.add(info['program_id'])
        except Erro as e:
            falhas.append((info, str(e)))
            # (R02) its own copy could not be rebuilt: a ROM given for it now installs it from scratch
            if info['program_id'] in pedidas:
                novas += [(e2, r2) for e2, r2 in roms if ENTRADAS[e2] == info['program_id']]
                n_tarefas += 1
        tarefa += 1
    if not novas and not falhas:   # nothing new to build: every game is ready (or no ROM was given at all)
        if prontos:
            print('progress 1 ' + ('Already built' if not refazer else 'Done'), flush=True)
            return 0
        print(T('Escolha a ROM do jogo no RecompLauncher.', "Choose the game's ROM in RecompLauncher."))
        return 2
    erro_entrada = None
    for entrada, rom in novas:
        try:
            info = conferir_rom(rom)
        except FileNotFoundError:
            erro_entrada = erro_entrada or f'wrong-input {entrada} ' + T('Esse arquivo não existe mais. Escolha a ROM de novo.', 'That file is no longer there. Choose the ROM again.')
            tarefa += 1
            continue
        except (Erro, OSError) as e:
            erro_entrada = erro_entrada or f'wrong-input {entrada} {e}'
            tarefa += 1
            continue
        if info['program_id'] != ENTRADAS[entrada]:
            erro_entrada = erro_entrada or f'wrong-input {entrada} ' + T(f'Essa ROM é de {info["nome"]}, não deste jogo.', f'That ROM is {info["nome"]}, not this game.')
            tarefa += 1
            continue
        try:   # a build cut short never looks finished
            os.remove(_marca(dest, info))
        except OSError:
            pass
        try:
            instalar_seguro(rom, dest, lambda t: print(t, flush=True), progresso_global(tarefa, n_tarefas), so_jogo=True)
            _grava_marca_jogo(dest, info, os.path.join(dest, info['dll']))
            prontos.add(info['program_id'])
            falhas = [(i, m) for i, m in falhas if i['program_id'] != info['program_id']]   # (R02) repaired from the ROM
        except Erro as e:
            falhas.append((info, str(e)))
        tarefa += 1
    if falhas:
        print(T('A preparação não terminou para:', 'The setup did not finish for:'), flush=True)
        for info, msg in falhas:
            print(f'{info["nome"]}: {msg}', flush=True)
    if erro_entrada:
        print(erro_entrada, flush=True)
    if falhas or erro_entrada:
        return 1
    print('progress 1 Done', flush=True)
    return 0


# ------------------------------------------------------------------ (10/12, v0.6) the engine of the window
# The window (Instalador.exe, C++ with the Windows 11 look) runs this exe as "instalador_motor.exe --motor instalar
# <rom> <pasta>" or "--motor atualizar <pasta>" and reads lines from it: "P <0-1> <step>", "L <log>", and at the end
# "OK <pasta>", "ERRO <message>" (line breaks as \n) or "CANCELADO <message>". It writes "cancelar" to stop; a closed
# pipe (the window is gone) stops too.
def _entrada():
    if sys.stdin is not None and getattr(sys.stdin, 'fileno', None) is not None:
        return sys.stdin
    try:
        import ctypes
        import msvcrt
        h = ctypes.windll.kernel32.GetStdHandle(-10)   # STD_INPUT_HANDLE
        if h in (0, -1, None):
            return None
        return open(msvcrt.open_osfhandle(h, os.O_RDONLY), 'r', encoding='utf-8', errors='replace', closefd=False)
    except Exception:
        return None


def motor(argv):
    _saida_utf8()
    ent = _entrada()

    def vigia():
        try:
            for linha in ent:
                if linha.strip() == 'cancelar':
                    break
        except Exception:
            pass
        parar_tudo()   # "cancelar", or the window closed the pipe
    if ent is not None:
        threading.Thread(target=vigia, daemon=True).start()
    else:   # (v0.7, Astra J10) said, so the window knows Cancel cannot reach this engine
        print('L ' + T('(sem canal de controle: o cancelamento não chega a este processo)', '(no control channel: cancelling cannot reach this process)'), flush=True)
    ult = [-1.0, '']

    def prog(p, t):
        if p - ult[0] >= 0.002 or t != ult[1] or p >= 1:
            ult[0], ult[1] = p, t
            print(f'P {p:.4f} {t}', flush=True)

    def log(t):
        for l in str(t).splitlines() or ['']:
            print('L ' + l, flush=True)
    try:
        if len(argv) >= 2 and argv[0] == 'atualizar':
            instalar_seguro(None, argv[1], log, prog, funcao=atualizar)
            dest = argv[1]
        elif len(argv) >= 3 and argv[0] == 'atualizacao':   # (v0.7) a game update (.cia): --motor atualizacao <cia> <pasta>
            cia_ = argv[1]
            instalar_seguro(None, argv[2], log, prog, funcao=lambda d, l, p: instalar_atualizacao(cia_, d, l, p))
            dest = argv[2]
        elif len(argv) >= 3 and argv[0] == 'instalar':
            instalar_seguro(argv[1], argv[2], log, prog)
            dest = argv[2]
        else:
            print('ERRO uso: --motor instalar <rom> <pasta> | --motor atualizar <pasta>', flush=True)
            return 2
        print('OK ' + dest, flush=True)
        return 0
    except Cancelado as e:
        print('CANCELADO ' + _esc_linha(str(e)), flush=True)
        return 3
    except Erro as e:
        print('ERRO ' + _esc_linha(str(e)), flush=True)
        return 1
    except Exception:
        print('ERRO ' + _esc_linha(T('Erro inesperado:', 'Unexpected error:') + '\n' + traceback.format_exc()[-1500:]), flush=True)
        return 1


def _esc_linha(t):
    """(v0.7, Astra J11) one line for the window: a backslash doubled FIRST, then a line break as backslash + n (the
    window undoes it the same way, so a path like D:\novo\nativo.dll stays whole)"""
    return t.replace('\r', '').replace('\\', '\\\\').replace('\n', '\\n')


def rodar_ferramenta():
    """Instalador.exe --ferramenta <extrair|gerar> args: runs the translation tool packed inside the exe"""
    import runpy
    if sys.stdout is None:   # (window exe: no console)
        sys.stdout = open(os.devnull, 'w')
    if sys.stderr is None:
        sys.stderr = sys.stdout
    for fluxo in (sys.stdout, sys.stderr):   # (0.8, issue #32) report in UTF-8 whatever the code page (GBK died on 'ç')
        try:
            fluxo.reconfigure(encoding='utf-8', errors='replace')
        except Exception:
            pass
    nome = sys.argv[2]
    sys.argv = [nome + '.py'] + sys.argv[3:]
    runpy.run_module(nome, run_name='__main__', alter_sys=True)


if __name__ == '__main__':
    if len(sys.argv) >= 3 and sys.argv[1] == '--ferramenta':
        rodar_ferramenta()
        sys.exit(0)
    if len(sys.argv) >= 2 and sys.argv[1] == '--motor':   # (v0.6) the engine of the window (Instalador.exe)
        sys.exit(motor(sys.argv[2:]))
    if len(sys.argv) >= 2 and sys.argv[1] == '--prepare':   # (09/12) RecompLauncher's setup step
        try:
            sys.exit(preparar(sys.argv[2:]))
        except SystemExit:
            raise
        except Exception:
            print(traceback.format_exc()[-1500:], flush=True)
            print(T('Erro inesperado na preparação.', 'Unexpected error during the setup.'), flush=True)
            sys.exit(1)
    if (len(sys.argv) >= 4 and sys.argv[1] == '--auto') or (len(sys.argv) >= 3 and sys.argv[1] == '--atualizar'):
        _saida_utf8()   # (0.8, issue #32) Portuguese/accented text must not depend on the code page (GBK, ...)
        ult = [0.0]

        def prog(p, t):
            if p - ult[0] >= 0.05 or p >= 1:
                ult[0] = p
                print(f'[{p * 100:5.1f}%] {t}', flush=True)
        try:
            if sys.argv[1] == '--atualizar':   # (v0.6) the install in that folder to this package's version
                instalar_seguro(None, sys.argv[2], lambda t: print(t, flush=True), prog, funcao=atualizar)
            else:
                instalar_seguro(sys.argv[2], sys.argv[3], lambda t: print(t, flush=True), prog)
        except Erro as e:
            print('ERRO:', e)
            sys.exit(1)
    else:
        janela()
