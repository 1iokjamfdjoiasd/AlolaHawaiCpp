"""Extrai os textos (português, inglês) do jogo, do launcher e do instalador -> idiomas/textos.json
Pega: T(literal, literal), nas duas formas (char e wchar_t), e as listas em pares marcadas em LISTAS (nomePt, nomeEn).
Mostra o que NÃO conseguiu ler (T com contas ou nomes no meio): esses são tratados à mão no código."""
import re, json, sys, os
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ARQ = ['frontend/main.cpp', 'frontend/relatorio_queda.h', 'frontend/placas_video.h', 'frontend/novidades_jogo.h', 'frontend/mods_multi.h', 'launcher/launcher.cpp',
       'launcher/launcher_extras.h', 'launcher/launcher_placa.h', 'launcher/launcher_shaders.h', 'launcher/instalador.cpp', 'atualiza.h', 'jogos.h']
LIT = r'(?:(?:u8|L)?"(?:[^"\\\n]|\\.)*"|PORTE_\w+)'
SEQ = LIT + r'(?:\s*' + LIT + r')*'

def valor(seq):
    out = ''
    for m in re.finditer(r'(?:u8|L)?"((?:[^"\\\n]|\\.)*)"|(PORTE_\w+)', seq):
        if m[2]: out += '{' + m[2] + '}'
        else: out += re.sub(r'\\(x[0-9a-fA-F]+|.)', lambda q: {'n': '\n', 't': '\t', '0': '\0'}.get(q[1], q[1]), m[1])
    return out

def semcoment(s):   # comentários viram espaços (sem mexer dentro de textos)
    return re.sub(r'"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)+\'|//[^\n]*|/\*.*?\*/', lambda m: m[0] if m[0][0] in '"\'' else re.sub(r'[^\n]', ' ', m[0]), s, flags=re.S)

pares, ruins = [], []
for a in ARQ:
    s = semcoment(open(os.path.join(R, a), encoding='utf-8').read())
    for m in re.finditer(r'(?<![\w.>])T\(', s):
        f = re.compile(r'\s*(' + SEQ + r')\s*,\s*(' + SEQ + r')\s*\)').match(s, m.end())
        ln = s.count('\n', 0, m.start()) + 1
        if f: pares.append((valor(f[1]), valor(f[2]), a, ln))
        else: ruins.append((a, ln, s[m.start():m.start() + 200].split('\n')[0]))
# listas em pares (nome em português, nome em inglês), no mesmo arquivo
LISTAS = [('kTeclaPt','kTeclaEn'),('kDestaquesPt','kDestaquesEn'),('pt','en'),('tf','tfEn'),('ts','tsEn'),('s3','s3En'),('loPt','loEn'),('opp','ope'),('ar','arEn'),('sp','spEn'),
          ('bg','bgEn'),('mp','me'),('ae','aeEn'),('rp','re'),('kAvisoPt','kAvisoEn'),('gp','ge'),('dirPt','dirEn'),('hp','he'),('gl','glEn'),('seloTxtPt','seloTxtEn'),
          ('kBtPt','kBtEn'),('kTitPt','kTitEn')]
def lista(s, nome):
    m = re.search(r'(?:const char\s*\*|const wchar_t\s*\*)(?:\s*const)?\s*' + nome + r'\s*\[[^\]]*\]\s*=\s*\{(.*?)\}\s*;', s, re.S)
    if not m: return None
    return [valor(x[0]) for x in re.finditer(SEQ, m[1])], s.count('\n', 0, m.start()) + 1
for a in ARQ:
    s = semcoment(open(os.path.join(R, a), encoding='utf-8').read())
    for p, e in LISTAS:
        lp, le = lista(s, p), lista(s, e)
        if lp and le:
            if len(lp[0]) != len(le[0]): print('LISTA DIFERENTE', a, p, e, len(lp[0]), len(le[0])); continue
            pares += [(x, y, a, lp[1]) for x, y in zip(lp[0], le[0]) if y]
    # { "pt", "en" ... } das conquistas, dos ajustes prontos e dos filtros
    for nome in ('kAch', 'kPredefs', 'nomes'):
        m = re.search(r'\b' + nome + r'\s*\[[^=;]*=\s*\{(.*?)\n?\s*\}\s*;', s, re.S)
        if not m: continue
        ln = s.count('\n', 0, m.start()) + 1
        if nome == 'kAch':   # id, nome pt, nome en, descrição pt, descrição en
            for q in re.finditer(r'\{\s*' + r'\s*,\s*'.join(['(' + SEQ + ')'] * 5), m[1]): pares += [(valor(q[2]), valor(q[3]), a, ln), (valor(q[4]), valor(q[5]), a, ln)]
        else:
            for q in re.finditer(r'(' + SEQ + r')\s*,\s*(' + SEQ + r')', m[1]): pares.append((valor(q[1]), valor(q[2]), a, ln))
if __name__ == '__main__':
    u = {}
    for pt, en, a, ln in pares: u.setdefault(en, {}).setdefault(pt, []).append(f'{a}:{ln}')
    json.dump([{'en': e, 'pt': list(p)} for e, p in u.items()], open(os.path.join(R, 'idiomas/textos.json'), 'w', encoding='utf-8'), ensure_ascii=False, indent=0)
    print('pares', len(pares), 'ingleses únicos', len(u), 'letras', sum(map(len, u)), 'com mais de um português', sum(len(p) > 1 for p in u.values()))
    if '-l' in sys.argv:   # lista numerada para traduzir
        with open(os.path.join(R, 'idiomas/lista.txt'), 'w', encoding='utf-8') as f:
            for i, (e, p) in enumerate(u.items()): f.write(f"{i}\t{e.replace(chr(10), '/n').replace(chr(0), '/0')}" + ('' if e[:1] != ' ' and e[-1:] != ' ' and e[:1].isupper() or len(e) > 50 else '\t<- ' + list(p)[0].replace(chr(10), '/n')) + '\n')
    if '-r' in sys.argv:
        for r in ruins: print('RUIM', *r)
    if '-d' in sys.argv:
        for e, p in u.items():
            if len(p) > 1: print('DUPLO', repr(e), p)
