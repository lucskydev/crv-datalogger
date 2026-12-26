#!/usr/bin/env python3
"""extrair-trecho: recorta uma janela de tempo dos logs brutos do CAN logger.

Uso:
  python3 extrair-trecho.py PASTA --inicio 10:04:15 --fim 10:06:30 [--data 2026-12-26]
                            [--ids 164,13A,324] [--fuso -3] [--saida trecho.zip]

- PASTA: cartão SD (arquivos .LOG no formato candump -L).
- --inicio/--fim: hora local (HH:MM:SS) ou data e hora (AAAA-MM-DD HH:MM:SS).
  Sem data, usa a data do primeiro log encontrado.
- --ids: filtra só esses IDs (hex, separados por vírgula). Sem isso, leva tudo.
- Saída: zip com um .LOG de cada janela (mesmo formato, pode ser lido por qualquer
  ferramenta candump) e um LEIAME.txt. Se não passar --saida, usa trecho-HHMMSS-HHMMSS.zip.
Pode repetir --inicio/--fim em pares para várias janelas.
Usa só a biblioteca padrão; lê só o necessário (busca binária), então é rápido em GB.
"""
import argparse, datetime, os, re, sys, zipfile

LINHA = re.compile(rb"^\((\d+\.\d+)\) \S+ ([0-9A-Fa-f]+)#")


def tempo_da_linha(b):
    m = LINHA.match(b)
    return float(m.group(1)) if m else None


def ler_linha_em(f, pos):
    """Primeira linha completa a partir de pos (descarta a parcial). Retorna (offset, bytes) ou (None, None)."""
    if pos > 0:
        f.seek(pos - 1)
        f.readline()  # termina a linha parcial
    off = f.tell()
    while True:
        lin = f.readline()
        if not lin:
            return None, None
        if tempo_da_linha(lin) is not None:
            return off, lin
        off = f.tell()


def achar_inicio(f, tamanho, alvo):
    """Menor offset de linha com tempo >= alvo."""
    lo, hi = 0, tamanho
    while hi - lo > 4096:
        meio = (lo + hi) // 2
        off, lin = ler_linha_em(f, meio)
        if off is None or tempo_da_linha(lin) >= alvo:
            hi = meio
        else:
            lo = meio
    f.seek(lo)
    if lo:
        f.readline()
    return f.tell()


def intervalo_arquivo(caminho):
    tam = os.path.getsize(caminho)
    with open(caminho, "rb") as f:
        _, l0 = ler_linha_em(f, 0)
        if l0 is None:
            return None
        f.seek(max(0, tam - 8192))
        ult = None
        for lin in f:
            if tempo_da_linha(lin) is not None:
                ult = lin
        return tempo_da_linha(l0), tempo_da_linha(ult), tam


def converter(txt, fuso, data_padrao):
    txt = txt.strip()
    if re.match(r"^\d{4}-\d\d-\d\d", txt):
        dt = datetime.datetime.strptime(txt, "%Y-%m-%d %H:%M:%S")
    else:
        h = datetime.datetime.strptime(txt, "%H:%M:%S").time()
        dt = datetime.datetime.combine(data_padrao, h)
    return (dt - datetime.timedelta(hours=fuso)).replace(tzinfo=datetime.timezone.utc).timestamp()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pasta")
    ap.add_argument("--inicio", action="append", required=True)
    ap.add_argument("--fim", action="append", required=True)
    ap.add_argument("--data", help="AAAA-MM-DD (padrão: dia do primeiro log)")
    ap.add_argument("--ids", help="IDs separados por vírgula")
    ap.add_argument("--fuso", type=float, default=-3.0)
    ap.add_argument("--saida")
    a = ap.parse_args()
    if len(a.inicio) != len(a.fim):
        sys.exit("Use o mesmo número de --inicio e --fim.")

    logs = sorted(os.path.join(a.pasta, n) for n in os.listdir(a.pasta) if n.upper().endswith(".LOG"))
    if not logs:
        sys.exit("Nenhum .LOG em " + a.pasta)
    info = {}
    for c in logs:
        r = intervalo_arquivo(c)
        if r:
            info[c] = r
    if not info:
        sys.exit("Os .LOG estão vazios.")
    primeiro = min(v[0] for v in info.values())
    if a.data:
        data = datetime.date.fromisoformat(a.data)
    else:
        data = (datetime.datetime.fromtimestamp(primeiro, datetime.timezone.utc)
                + datetime.timedelta(hours=a.fuso)).date()
    ids = {i.strip().upper() for i in a.ids.split(",")} if a.ids else None

    nome = a.saida or "trecho-%s-%s.zip" % (a.inicio[0].replace(":", "")[-6:], a.fim[0].replace(":", "")[-6:])
    leiame = ["Janelas extraídas (hora local, fuso %+g):" % a.fuso]
    total = 0
    with zipfile.ZipFile(nome, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for k, (i0, i1) in enumerate(zip(a.inicio, a.fim), 1):
            t0, t1 = converter(i0, a.fuso, data), converter(i1, a.fuso, data)
            if t1 <= t0:
                sys.exit("--fim deve ser depois de --inicio (%s)" % i0)
            saida = []
            for c, (ini, fim, tam) in info.items():
                if fim < t0 or ini > t1:
                    continue
                with open(c, "rb") as f:
                    f.seek(achar_inicio(f, tam, t0))
                    for lin in f:
                        t = tempo_da_linha(lin)
                        if t is None:
                            continue
                        if t < t0:
                            continue
                        if t > t1:
                            break
                        if ids is not None:
                            m = LINHA.match(lin)
                            if m.group(2).decode().upper() not in ids:
                                continue
                        saida.append(lin)
            total += len(saida)
            arq = "janela%d_%s_a_%s.LOG" % (k, i0.replace(":", "").replace(" ", "_")[-6:], i1.replace(":", "").replace(" ", "_")[-6:])
            z.writestr(arq, b"".join(saida))
            leiame.append("%s: %s a %s -> %d quadros%s" % (arq, i0, i1, len(saida), " (IDs: %s)" % ",".join(sorted(ids)) if ids else ""))
            if not saida:
                print("AVISO: janela %d sem quadros (hora fora dos logs?)" % k)
        z.writestr("LEIAME.txt", "\n".join(leiame) + "\n")
    print("\n".join(leiame))
    print("Pronto: %s (%.1f MB)" % (nome, os.path.getsize(nome) / 1e6))


if __name__ == "__main__":
    main()
