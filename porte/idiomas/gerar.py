"""Junta as traduções (es, fr, de, it, ja, ko, zh .txt: "número|texto") e gera idiomas_textos.h.
O número aponta para base_ids.json (o texto em inglês daquele número) ou para extras.txt. Texto novo no programa: rodar
extrair.py, ver o que falta (este programa avisa) e pôr linhas novas em extras.txt (número|inglês|es|fr|de|it|ja|ko|zh).
As seis de 22/12 (nl, id, pl, vi, tr, ru) trazem tudo no próprio arquivo: a linha nova vai também neles (número|texto; mN| = linha N do motor.txt).
Letra nova: rodar ../fontes/gerar_fontes.py. Quem não tem tradução aparece em inglês. uso: py -3 -X utf8 -I gerar.py"""
import json, os, re, sys
A = os.path.dirname(os.path.abspath(__file__)); L7 = ['es', 'fr', 'de', 'it', 'ja', 'ko', 'zh']; L = L7 + ['nl', 'id', 'pl', 'vi', 'tr', 'ru']   # (a ordem de idiomas.h; nunca mudar, só acrescentar no fim)
troca = lambda s: s.replace('/n', '\n') if '://' not in s else re.sub(r'(?<!:/)/n', '\n', s)
def des(s): return re.sub(r'/0', '\0', troca(s)) if '/0*' in s or s.endswith('/0') else troca(s)
base = json.load(open(A + '/base_ids.json', encoding='utf-8')); en = {i: x['en'] for i, x in enumerate(base)}; tr = {l: {} for l in L}; ruim = 0; motor = {}
def leia(p):
    for n, l in enumerate(open(p, encoding='utf-8').read().split('\n')):
        if l: yield n + 1, l
for l in L:
    for n, x in leia(f'{A}/{l}.txt'):
        i, t = x.split('|', 1)
        if i[0] == 'm': motor.setdefault(l, {})[int(i[1:])] = t   # (as línguas de 22/12 trazem o motor e os extras no próprio arquivo)
        else: tr[l][int(i)] = des(t)
for n, x in leia(A + '/extras.txt'):
    c = x.split('|'); assert len(c) == 9, (n, len(c)); en[int(c[0])] = des(c[1])
    for l, t in zip(L7, c[2:]): tr[l][int(c[0])] = des(t)
# os espaços do fim vêm do inglês (os editores costumam cortá-los); a pontuação larga do japonês / chinês já tem o seu
for l in L:
    for i, t in tr[l].items():
        e = en.get(i, ''); n = len(e) - len(e.rstrip(' ')); t = t.rstrip(' ')
        if n and not t.endswith(tuple('（：「“『')): t += ' ' * n
        tr[l][i] = t or ' '
esp = lambda s: re.findall(r'%(?!%)[-+0-9.]*l*[a-zA-Z]|\{\d\}|\{PORTE_\w+\}', s)
latinas = [l for l in L if l not in ('ja', 'ko', 'zh')]
for i, e in en.items():
    for l in L:
        t = tr[l].get(i)
        if t is None:
            if l in L7 and len(e) > 6 and not re.fullmatch(r'[\d:x]+|Anime4K|ScaleForce', e): print('FALTA', l, i, repr(e)); ruim += 1
            continue
        if esp(e) != esp(t): print('FORMATO', l, i, esp(e), esp(t)); ruim += 1
        if e.count('\0') != t.count('\0') or e.count('\n') != t.count('\n'): print('LINHAS', l, i, repr(e[:50]), repr(t[:50])); ruim += 1
        if l in latinas or l == 'ko':
            for f, nome in ((lambda s: s[:1] == ' ', 'começo'), (lambda s: s[-1:] == ' ', 'fim')):
                if f(e) != f(t): print('ESPAÇO', nome, l, i, repr(e[-30:] if nome == 'fim' else e[:30]), repr(t[-30:] if nome == 'fim' else t[:30]))
def c(s):
    s = s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t').replace('\0', '\\0')
    return '"' + re.sub(r'\{(PORTE_\w+)\}', r'" \1 "', s) + '"'
linhas = {}
for i, e in en.items():
    if any(i in tr[l] for l in L): linhas.setdefault(e.split('\0')[0], (e, [tr[l].get(i) for l in L]))
with open(A + '/idiomas_textos.h', 'w', encoding='utf-8', newline='\n') as f:
    f.write('// GERADO por gerar.py: não editar. Inglês -> es, fr, de, it, ja, ko, zh, nl, id, pl, vi, tr, ru\n')
    for k, (e, v) in sorted(linhas.items()): f.write('{ ' + c(k) + ', { ' + ', '.join('TX(' + c(x) + ')' if x is not None else 'TX("")' for x in v) + ' } },\n')
print(len(linhas), 'textos,', ruim, 'problemas'); 
for l in ('ja', 'ko', 'zh'): print(l, 'letras diferentes:', len({ch for t in tr[l].values() for ch in t if ord(ch) > 0x2E7F}))

# ---- o motor do instalador (Python): motor.txt (inglês|es|fr|de|it|ja|ko|zh, com {1} {2} no lugar dos nomes) -> instalador/idiomas_motor.py
M = {}
for n, x in leia(A + '/motor.txt'):
    c_ = x.split('|'); assert len(c_) == 8, (n, len(c_), x[:60])
    k = len(M.get('es', {})) + 1
    for l, t in list(zip(L7, c_[1:])) + [(l, motor[l][k]) for l in L[7:]]:
        assert sorted(re.findall(r'\{\d\}', t)) == sorted(re.findall(r'\{\d\}', c_[0])), (n, l)
        fim = len(c_[0]) - len(c_[0].rstrip(' ')); t = t.rstrip(' ')
        M.setdefault(l, {})[c_[0]] = t + (' ' * fim if not t.endswith(('：', '（')) else '')
with open(os.path.join(A, '..', '..', 'instalador', 'idiomas_motor.py'), 'w', encoding='utf-8', newline='\n') as f:
    f.write('# GERADO por porte_recomp/idiomas/gerar.py (motor.txt): não editar\nTEXTOS = ' + json.dumps(M, ensure_ascii=False, indent=0) + '\n')
print('motor:', len(M['es']), 'textos')
