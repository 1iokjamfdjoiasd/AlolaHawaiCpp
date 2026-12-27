"""Lê o "Resto do registro, comprimido" de um relatório. uso: py -3 -X utf8 ler_diagnostico.py <nº da issue | arquivo com o texto>"""
import base64, re, subprocess, sys
from compression import zstd
a = sys.argv[1]
t = subprocess.run(['gh', 'issue', 'view', a, '-R', '1iokjamfdjoiasd/AlolaHawaiCpp', '--comments', '--json', 'body,comments', '-q', '.body, .comments[].body'],
                   capture_output=True, encoding='utf-8').stdout if a.isdigit() else open(a, encoding='utf-8').read()
m = re.search(r'ALOLA1\.([A-Za-z0-9_-]+)', t)
if not m: sys.exit('sem diagnóstico comprimido')
b = m[1]
sys.stdout.reconfigure(encoding='utf-8')
print(zstd.decompress(base64.urlsafe_b64decode(b + '=' * (-len(b) % 4))).decode('utf-8', 'replace'))
