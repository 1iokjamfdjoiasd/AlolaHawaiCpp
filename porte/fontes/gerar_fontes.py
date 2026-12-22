r"""Gera ui_fontes.bin: o atlas das fontes do menu (0.5) em SDF (campo de distância com sinal), que fica nítido em
qualquer tamanho. Três estilos, como no desenho A2: Nunito ExtraBold (texto), Nunito Black (destaques) e Anton (títulos).
Fontes: Google Fonts (SIL Open Font License 1.1, OFL-*.txt ao lado).

uso: python -I gerar_fontes.py   (gera ui_fontes.bin nesta pasta; o .rc do exe o embute como recurso)

Formato (little endian):
  'AFN1', u16 largura, u16 altura, u16 estilos, f32 tamanho_base, f32 alcance_sdf
  por estilo: u16 glifos, depois por glifo: u32 cp, u16 x, y, w, h, f32 ox, oy, avanço   (em px do tamanho_base)
  depois os pixels do atlas (1 byte cada, 0.5 = a borda da letra)
  oy é relativo ao "topo do texto" = linha de base - 0,95 x tamanho (o mesmo de antes com a DejaVu)
"""
import os
import struct
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import distance_transform_edt

AQUI = os.path.dirname(os.path.abspath(__file__))
BASE = 48            # tamanho em que as letras ficam guardadas (px)
ALCANCE = 6.0        # px de distância guardados em volta da borda (sombra/contorno/nitidez)
SS = 4               # desenho em 4x antes de medir a distância (borda precisa)
LARG = 2048

ESTILOS = [
    ('Nunito[wght].ttf', 800),   # 0 texto
    ('Nunito[wght].ttf', 900),   # 1 destaque
    ('Anton-Regular.ttf', None), # 2 títulos
]
CPS = list(range(32, 127)) + list(range(160, 256)) + [
    0x2026, 0x2039, 0x203A, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x00B7, 0x2190, 0x2191, 0x2192,
    0x2193, 0x2713, 0x00D7, 0x2605, 0x25CF, 0x20AC]
# (22/12) the letters of the languages in porte_recomp/idiomas (Polish, Turkish, Vietnamese, Russian...): only the ones used, so the
# atlas keeps room for the letters taken from Windows (fonte_sistema.h)
for _a in ('es', 'fr', 'de', 'it', 'nl', 'id', 'pl', 'vi', 'tr', 'ru'):
    _t = open(os.path.join(AQUI, '..', 'idiomas', _a + '.txt'), encoding='utf-8').read()
    CPS += [ord(c) for c in _t + _t.upper() if 0xFF < ord(c) < 0x2E80 and len(c) == 1 and not 0x300 <= ord(c) < 0x370]
CPS += [ord(c) for c in 'ĄĆĘŁŃÓŚŹŻąćęłńóśźżĞğİıŞş']
CPS = sorted(set(CPS))


def fonte(arq, peso, tam):
    f = ImageFont.truetype(os.path.join(AQUI, arq), tam)
    if peso is not None:
        f.set_variation_by_axes([peso])
    return f


def glifo_sdf(f_hi, f_base, ch):
    """o campo de distância de uma letra, no tamanho BASE, com a borda de ALCANCE em volta"""
    l, t, r, b = f_hi.getbbox(ch, anchor='ls')   # relativo à linha de base (y negativo = acima)
    if r <= l or b <= t:
        return None, 0, 0
    pad = int(ALCANCE * SS) + SS
    w, h = r - l + 2 * pad, b - t + 2 * pad
    w += (-w) % SS
    h += (-h) % SS
    img = Image.new('L', (w, h), 0)
    ImageDraw.Draw(img).text((pad - l, pad - t), ch, font=f_hi, fill=255, anchor='ls')
    a = np.asarray(img, dtype=np.float32) / 255.0
    dentro = a > 0.5
    d = distance_transform_edt(~dentro) - distance_transform_edt(dentro)   # >0 fora, <0 dentro (px em 4x)
    d = d / SS
    d = d.reshape(h // SS, SS, w // SS, SS).mean(axis=(1, 3))
    v = np.clip(0.5 - d / (2 * ALCANCE), 0, 1)
    # posição do canto superior esquerdo da imagem em relação à origem (x) e à linha de base (y), em px BASE
    ox = (l - pad) / SS
    oy = (t - pad) / SS
    return (v * 255 + 0.5).astype(np.uint8), ox, oy


def main():
    estilos = []
    for arq, peso in ESTILOS:
        f_hi = fonte(arq, peso, BASE * SS)
        f_b = fonte(arq, peso, BASE)
        gl = []
        falta = bytes(f_b.getmask(''))   # a "caixinha" que a fonte desenha para o que ela não tem
        for cp in CPS:
            ch = chr(cp)
            if cp not in (32, 160) and (f_hi.getmask(ch).getbbox() is None or bytes(f_b.getmask(ch)) == falta):
                continue   # sem desenho nesta fonte (o jogo procura nos outros estilos)
            adv = f_hi.getlength(ch) / SS
            img, ox, oy = glifo_sdf(f_hi, f_b, ch) if cp not in (32, 160) else (None, 0, 0)
            gl.append((cp, img, ox, oy, adv))
        estilos.append(gl)
    # empacota em linhas (prateleiras)
    x = y = 2
    linha_h = 0
    pos = []
    for gl in estilos:
        p = []
        for cp, img, ox, oy, adv in gl:
            if img is None:
                p.append((0, 0, 0, 0))
                continue
            h, w = img.shape
            if x + w + 2 > LARG:
                x, y, linha_h = 2, y + linha_h + 2, 0
            p.append((x, y, w, h))
            x += w + 2
            linha_h = max(linha_h, h)
        pos.append(p)
    alt = y + linha_h + 2
    alt += (-alt) % 4
    atlas = np.zeros((alt, LARG), np.uint8)
    for gl, p in zip(estilos, pos):
        for (cp, img, ox, oy, adv), (gx, gy, w, h) in zip(gl, p):
            if img is not None:
                atlas[gy:gy + h, gx:gx + w] = img
    out = bytearray(b'AFN1' + struct.pack('<HHHff', LARG, alt, len(estilos), BASE, ALCANCE))
    for gl, p in zip(estilos, pos):
        out += struct.pack('<H', len(gl))
        for (cp, img, ox, oy, adv), (gx, gy, w, h) in zip(gl, p):
            out += struct.pack('<IHHHHfff', cp, gx, gy, w, h, ox, oy + 0.95 * BASE, adv)
    out += atlas.tobytes()
    with open(os.path.join(AQUI, 'ui_fontes.bin'), 'wb') as f:
        f.write(out)
    Image.fromarray(atlas).save(os.path.join(AQUI, 'ui_fontes_previa.png'))
    print(f'atlas {LARG}x{alt}, {sum(len(g) for g in estilos)} glifos em {len(estilos)} estilos, {len(out) // 1024} KB')


main()
