#!/usr/bin/env python3
"""Gera um pacote pequeno de análise a partir dos .LOG do logger CAN (formato candump -L) e do MARCAS.TXT.

Uso:
    python3 resumo-viagem.py PASTA_COM_OS_LOGS [--gpx trajeto.gpx] [--saida pacote.zip]

A pasta é a do cartão SD (arquivos .LOG e MARCAS.TXT). O script só lê; nada é alterado nem apagado.
Funciona só com a biblioteca padrão do Python 3.8 ou mais novo. Com o numpy instalado
(sudo apt install python3-numpy) fica mais rápido e acrescenta estatísticas de palavras de 16 bits.
"""
import argparse
import binascii
import bisect
import csv
import datetime
import io
import json
import math
import os
import re
import sys
import time
import zipfile
from collections import defaultdict

try:
    import numpy as np
except Exception:  # numpy é opcional
    np = None

VERSAO_SCRIPT = "1.1"

# Período nominal de cada ID (ms), medido em 22/12 e 25/12/2026
NOMINAL_MS = {
    "136": 10, "13A": 10, "13F": 10, "158": 10, "164": 10, "17C": 10, "188": 10, "18E": 10,
    "196": 10, "197": 10, "3F8": 10, "039": 16.7, "1A4": 20, "1AA": 20, "1B0": 20, "1D0": 20,
    "1DC": 20, "294": 40, "295": 40, "320": 100, "324": 100, "37C": 100, "305": 105.8,
    "405": 300, "40C": 300, "428": 300, "454": 300, "465": 300, "6D9": 308.5,
}
SEM_CHECKSUM = {"196", "197", "3F8"}  # outro formato de checksum
SEM_CONTADOR = {"1D0"}  # os bits 5-4 do último byte não são um contador simples neste ID
# Fronteiras de marcha em rpm por km/h (5/4, 4/3, 3/2, 2/1), as mesmas do firmware 0.2
FRONTEIRAS = (22.5, 35.0, 54.0, 86.0)
SELETOR = {1: "P", 2: "R", 4: "N", 8: "D"}

# soma dos dois nibbles de cada byte, para a conferência do checksum Honda em C puro
NIB = bytes(((b >> 4) + (b & 0xF)) for b in range(256))


# Consultas OBD feitas pelo logger a partir do firmware 0.3 (quadros de 29 bits). Mesmas fórmulas do firmware.
OBD_PIDS = [  # pid, nome da coluna, fórmula (A, B = bytes de dados)
    (0x05, "agua_c", lambda a, b: a - 40), (0x04, "carga_pct", lambda a, b: a * 100.0 / 255),
    (0x11, "borboleta_pct", lambda a, b: a * 100.0 / 255), (0x49, "pedal_d_pct", lambda a, b: a * 100.0 / 255),
    (0x4A, "pedal_e_pct", lambda a, b: a * 100.0 / 255), (0x0B, "map_kpa", lambda a, b: a),
    (0x10, "maf_gs", lambda a, b: (a * 256 + b) / 100.0), (0x06, "stft_pct", lambda a, b: (a - 128) * 100.0 / 128),
    (0x34, "lambda", lambda a, b: (a * 256 + b) / 32768.0), (0x0E, "avanco_graus", lambda a, b: a / 2.0 - 64),
    (0x0F, "ar_adm_c", lambda a, b: a - 40), (0x42, "tensao_v", lambda a, b: (a * 256 + b) / 1000.0),
    (0x33, "baro_kpa", lambda a, b: a), (0x3C, "catalisador_c", lambda a, b: (a * 256 + b) / 10.0 - 40),
    (0x1F, "tempo_partida_s", lambda a, b: a * 256 + b), (0x0C, "rpm_obd", lambda a, b: (a * 256 + b) / 4.0),
    (0x0D, "vel_obd_kmh", lambda a, b: a),
]
OBD_POR_PID = {pid: (nome, f) for pid, nome, f in OBD_PIDS}
OBD_COMBYTES2 = {0x10, 0x34, 0x3C, 0x42, 0x1F, 0x0C}


def soma_nibbles_id(idstr):
    return sum(int(c, 16) for c in idstr)


def marcha_de(rel):
    if rel < FRONTEIRAS[0]:
        return "5"
    if rel < FRONTEIRAS[1]:
        return "4"
    if rel < FRONTEIRAS[2]:
        return "3"
    if rel < FRONTEIRAS[3]:
        return "2"
    return "1"


def hora_local(epoch, fuso):
    return time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(epoch + fuso * 3600))


def log(msg):
    print(msg, file=sys.stderr, flush=True)


def listar_logs(pasta):
    arqs = []
    for nome in os.listdir(pasta):
        if nome.upper().endswith(".LOG"):
            caminho = os.path.join(pasta, nome)
            primeiro = None
            with open(caminho, "rb") as f:
                for linha in f:
                    m = re.match(rb"\((\d+\.\d+)\)", linha)
                    if m:
                        primeiro = float(m.group(1))
                        break
            if primeiro is not None:
                arqs.append((primeiro, caminho))
    arqs.sort()
    return [c for _, c in arqs]


def ler_marcas(pasta):
    marcas = []
    perdas_buf = perdas_hw = 0
    fechados = 0
    caminho = None
    for nome in os.listdir(pasta):
        if nome.upper() == "MARCAS.TXT":
            caminho = os.path.join(pasta, nome)
    if not caminho:
        return marcas, 0, 0, 0, None
    for linha in open(caminho, encoding="utf-8", errors="replace"):
        linha = linha.strip()
        if linha.startswith("# fechado"):
            fechados += 1
            for k, v in re.findall(r"(perdas_buffer|perdas_hw)=(\d+)", linha):
                if k == "perdas_buffer":
                    perdas_buf += int(v)
                else:
                    perdas_hw += int(v)
            continue
        p = linha.split(";")
        if len(p) >= 4 and p[0].isdigit():
            try:
                marcas.append((int(p[0]), float(p[2]), p[1], p[3]))
            except ValueError:
                pass
    return marcas, perdas_buf, perdas_hw, fechados, caminho


class Resumo:
    def __init__(self, arquivos, fuso):
        self.arquivos = arquivos
        self.fuso = fuso
        self.linhas_invalidas = 0
        self.total_quadros = 0
        self.idx = []  # (segundo, indice_arquivo, deslocamento) no primeiro quadro de cada segundo
        self.rows1 = []
        self.obd = {}          # segundo -> {pid: (valor, ecu)}
        self.obd_pedidos = {}  # pid -> pedidos
        self.obd_resp = {}     # pid -> respostas (de qualquer ECU)
        self.obd_ecu = {}      # ecu -> respostas
        self.stats_csv = io.StringIO()
        self.saude_csv = io.StringIO()
        self.w_stats = csv.writer(self.stats_csv)
        self.w_saude = csv.writer(self.saude_csv)
        self.w_stats.writerow(["minuto_utc", "hora_local", "id", "tipo", "indice", "min", "max", "media", "distintos", "mudancas"])
        self.w_saude.writerow(["minuto_utc", "hora_local", "id", "quadros", "falhas_checksum", "saltos_contador", "atrasos", "intervalo_max_ms"])
        self.anom = []  # (t, tipo, id)
        self.saude_total = defaultdict(lambda: [0, 0, 0, 0, 0.0])  # id: quadros, bad, jump, late, dtmax
        self.id_nib = {}
        self.arqs_info = []  # (caminho, t0, t1, quadros)

    # ---------- passagem principal ----------
    def processar(self):
        bufs = {}          # id -> [dlc, bytearray]
        minuto = None
        saude = {}         # id -> [n, bad, jump, late, dtmax]
        ult_t = {}
        ult_cnt = {}
        seg_atual = None
        S = None
        carry = {}
        t_inicio = time.time()

        def novo_seg():
            return {"n": 0, "vs": 0, "vn": 0, "vmax": 0, "rs": 0, "rn": 0, "rmax": 0, "freio": 0, "acel": 0,
                    "esq": 0, "dir": 0}

        def fechar_segundo(s, S):
            vel_med = (S["vs"] / S["vn"] / 100.0) if S["vn"] else None
            rpm_med = (S["rs"] / S["rn"]) if S["rn"] else None
            sel = carry.get("sel")
            rel = ""
            marcha = ""
            if vel_med is not None and rpm_med is not None and vel_med >= 4 and rpm_med >= 950 and sel == 8:
                rel = rpm_med / vel_med
                marcha = marcha_de(rel)
            def v(k, f=lambda x: x):
                x = carry.get(k)
                return "" if x is None else f(x)
            self.rows1.append([
                s, hora_local(s, self.fuso), S["n"],
                "" if vel_med is None else round(vel_med, 2), round(S["vmax"] / 100.0, 2) if S["vn"] else "",
                "" if rpm_med is None else round(rpm_med), S["rmax"] if S["rn"] else "",
                SELETOR.get(sel, "" if sel is None else "%02X" % sel), "" if rel == "" else round(rel, 1), marcha,
                v("agua", lambda x: x - 40), v("iat", lambda x: x - 40), v("a13"),
                S["freio"], S["acel"], v("estac"), v("ac"), v("parado"), S["esq"], S["dir"], v("cinto"), v("farol"),
            ])

        def descarregar_minuto(m):
            hl = hora_local(m * 60, self.fuso)
            for idb, (dlc, buf) in bufs.items():
                if dlc == 0 or len(buf) < dlc:
                    continue
                n = len(buf) // dlc
                if np is not None:
                    arr = np.frombuffer(bytes(buf[: n * dlc]), dtype=np.uint8).reshape(n, dlc)
                    for k in range(dlc):
                        c = arr[:, k]
                        self.w_stats.writerow([m * 60, hl, idb, "b", k, int(c.min()), int(c.max()), "%.2f" % c.mean(),
                                               len(np.unique(c)), int(np.count_nonzero(np.diff(c.astype(np.int16))))])
                    for k in range(dlc - 1):
                        w = (arr[:, k].astype(np.uint16) << 8) | arr[:, k + 1]
                        self.w_stats.writerow([m * 60, hl, idb, "w", k, int(w.min()), int(w.max()), "%.2f" % w.mean(),
                                               len(np.unique(w)), int(np.count_nonzero(np.diff(w.astype(np.int32))))])
                else:
                    for k in range(dlc):
                        c = bytes(buf[k::dlc])
                        self.w_stats.writerow([m * 60, hl, idb, "b", k, min(c), max(c), "%.2f" % (sum(c) / len(c)),
                                               len(set(c)), ""])
            bufs.clear()
            for idb, r in saude.items():
                self.w_saude.writerow([m * 60, hl, idb, r[0], r[1], r[2], r[3], round(r[4] * 1000, 1)])
                tot = self.saude_total[idb]
                tot[0] += r[0]; tot[1] += r[1]; tot[2] += r[2]; tot[3] += r[3]
                tot[4] = max(tot[4], r[4])
            saude.clear()

        for ai, caminho in enumerate(self.arquivos):
            off = 0
            t_primeiro = t_ultimo = None
            quadros_arq = 0
            with open(caminho, "rb") as f:
                for linha in f:
                    tam = len(linha)
                    try:
                        p = linha.split()
                        t = float(p[0][1:-1])
                        idb_b, _, hexd = p[2].partition(b"#")
                        d = binascii.unhexlify(hexd) if hexd != b"R" else b""
                        idb = idb_b.decode()
                    except Exception:
                        self.linhas_invalidas += 1
                        off += tam
                        continue
                    quadros_arq += 1
                    self.total_quadros += 1
                    if t_primeiro is None:
                        t_primeiro = t
                    t_ultimo = t
                    s = int(t)
                    if s != seg_atual:
                        if seg_atual is not None:
                            fechar_segundo(seg_atual, S)
                        seg_atual = s
                        S = novo_seg()
                        self.idx.append((s, ai, off))
                        m = s // 60
                        if m != minuto:
                            if minuto is not None:
                                descarregar_minuto(minuto)
                            minuto = m
                    S["n"] += 1
                    off += tam
                    dlc = len(d)
                    if len(idb) > 3:
                        # quadro de 29 bits: não segue o checksum/contador da Honda; só interessa o OBD
                        if idb == "18DB33F1" and dlc >= 3 and d[1] == 1:
                            self.obd_pedidos[d[2]] = self.obd_pedidos.get(d[2], 0) + 1
                        elif idb.startswith("18DAF1") and dlc >= 3 and d[1] == 0x41:
                            pid = d[2]
                            self.obd_resp[pid] = self.obd_resp.get(pid, 0) + 1
                            ecu = idb[-2:]
                            self.obd_ecu[ecu] = self.obd_ecu.get(ecu, 0) + 1
                            fp = OBD_POR_PID.get(pid)
                            if fp and dlc >= 4 and (pid not in OBD_COMBYTES2 or dlc >= 5):
                                a_, b_ = d[3], (d[4] if dlc >= 5 else 0)
                                seg = self.obd.setdefault(s, {})
                                if pid not in seg or ecu == "11":
                                    seg[pid] = (fp[1](a_, b_), ecu)
                        continue
                    # buffers por minuto
                    b = bufs.get(idb)
                    if b is None:
                        bufs[idb] = [dlc, bytearray(d)]
                    elif b[0] == dlc:
                        b[1] += d
                    # saúde
                    r = saude.get(idb)
                    if r is None:
                        r = saude[idb] = [0, 0, 0, 0, 0.0]
                    r[0] += 1
                    if dlc and idb not in SEM_CHECKSUM:
                        ns = self.id_nib.get(idb)
                        if ns is None:
                            ns = self.id_nib[idb] = soma_nibbles_id(idb)
                        if ((ns + sum(d.translate(NIB))) & 0xF) != 8:
                            r[1] += 1
                            if len(self.anom) < 20000:
                                self.anom.append((t, "checksum", idb))
                        cnt = (d[-1] >> 4) & 3
                        pc = ult_cnt.get(idb)
                        if idb not in SEM_CONTADOR and pc is not None and cnt != pc and cnt != ((pc + 1) & 3):
                            r[2] += 1
                            if len(self.anom) < 20000:
                                self.anom.append((t, "contador", idb))
                        ult_cnt[idb] = cnt
                    pt = ult_t.get(idb)
                    if pt is not None:
                        dt = t - pt
                        nom = NOMINAL_MS.get(idb)
                        if dt < 5.0:
                            if dt > r[4]:
                                r[4] = dt
                            if nom and dt > 3 * nom / 1000.0:
                                r[3] += 1
                                if len(self.anom) < 20000:
                                    self.anom.append((t, "atraso", idb))
                    ult_t[idb] = t
                    # decodificação para 1 Hz
                    if idb == "158" and dlc >= 2:
                        v = (d[0] << 8) | d[1]
                        S["vs"] += v; S["vn"] += 1
                        if v > S["vmax"]:
                            S["vmax"] = v
                    elif idb == "17C" and dlc >= 5:
                        rpm = (d[2] << 8) | d[3]
                        S["rs"] += rpm; S["rn"] += 1
                        if rpm > S["rmax"]:
                            S["rmax"] = rpm
                        if d[4] & 1:
                            S["freio"] = 1
                        if d[4] & 0x80:
                            S["acel"] = 1
                    elif idb == "188" and dlc >= 4:
                        carry["sel"] = d[3]
                    elif idb == "324" and dlc >= 2:
                        carry["agua"] = d[0]; carry["iat"] = d[1]
                    elif idb == "13A" and dlc >= 1:
                        carry["a13"] = d[0]
                    elif idb == "164" and dlc >= 3:
                        carry["farol"] = d[0] & 1
                        carry["estac"] = (d[0] >> 2) & 1
                        carry["ac"] = (d[2] >> 6) & 1
                        carry["parado"] = (d[2] >> 7) & 1
                    elif idb == "294" and dlc >= 1:
                        if d[0] & 0x20:
                            S["esq"] = 1
                        if d[0] & 0x40:
                            S["dir"] = 1
                    elif idb == "305" and dlc >= 1:
                        carry["cinto"] = (d[0] >> 7) & 1
                    if self.total_quadros % 2000000 == 0:
                        log("  %d milhões de quadros (%.0f s)" % (self.total_quadros // 1000000, time.time() - t_inicio))
            self.arqs_info.append((caminho, t_primeiro, t_ultimo, quadros_arq))
        if seg_atual is not None:
            fechar_segundo(seg_atual, S)
        if minuto is not None:
            descarregar_minuto(minuto)

    # ---------- trechos brutos ----------
    def extrair(self, t0, t1):
        """Linhas brutas (bytes) com t0 <= t <= t1, lendo direto da posição do segundo inicial."""
        segs = [x[0] for x in self.idx]
        k = max(0, bisect.bisect_right(segs, int(t0)) - 1)
        saida = []
        ai, off = self.idx[k][1], self.idx[k][2]
        while ai < len(self.arquivos):
            with open(self.arquivos[ai], "rb") as f:
                f.seek(off)
                for linha in f:
                    try:
                        t = float(linha.split(b")", 1)[0][1:])
                    except Exception:
                        continue
                    if t > t1:
                        return saida
                    if t >= t0:
                        saida.append(linha)
            ai += 1
            off = 0
        return saida


CABECALHO_1HZ = ["t_utc", "hora_local", "quadros", "vel_kmh", "vel_max_kmh", "rpm", "rpm_max", "seletor", "rpm_por_kmh",
                 "marcha_estimada", "agua_c", "ar_adm_c", "bruto_13A_b0", "freio", "acelerador", "freio_estac",
                 "ar_cond", "motor_parado", "seta_esq", "seta_dir", "cinto_solto", "farol_baixo"]


def ler_gpx(caminho):
    import xml.etree.ElementTree as ET
    pts = []
    for ev, el in ET.iterparse(caminho):
        if el.tag.split("}")[-1] != "trkpt":
            continue
        lat = float(el.get("lat")); lon = float(el.get("lon"))
        ele = vel = None
        tt = None
        for c in el.iter():
            nome = c.tag.split("}")[-1]
            if nome == "ele" and c.text:
                ele = float(c.text)
            elif nome == "time" and c.text:
                s = re.sub(r"\.\d+", "", c.text.strip()).replace("Z", "+00:00")
                tt = datetime.datetime.fromisoformat(s).timestamp()
            elif nome == "speed" and c.text:
                try:
                    vel = float(c.text)
                except ValueError:
                    pass
        el.clear()
        if tt is not None:
            pts.append([tt, lat, lon, ele, vel])
    pts.sort()
    return pts


def haversine(a, b):
    R = 6371000.0
    p1, p2 = math.radians(a[1]), math.radians(b[1])
    dphi = p2 - p1
    dl = math.radians(b[2] - a[2])
    h = math.sin(dphi / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * R * math.asin(math.sqrt(h))


def juntar_gpx(rows1, pts, ocultar_km):
    """Acrescenta lat, lon, alt e velocidade do GPS às linhas de 1 Hz. Devolve (lag_s, razao, n) estimados."""
    if not pts:
        return None
    # velocidade derivada quando o GPX não traz <speed>
    cum = [0.0]
    for i in range(1, len(pts)):
        d = haversine(pts[i - 1], pts[i])
        dt = pts[i][0] - pts[i - 1][0]
        if pts[i][4] is None and dt > 0:
            pts[i][4] = d / dt
        cum.append(cum[-1] + d)
    if pts[0][4] is None and len(pts) > 1:
        pts[0][4] = pts[1][4]
    total = cum[-1]
    esconder = [(c < ocultar_km * 1000 or total - c < ocultar_km * 1000) for c in cum] if ocultar_km > 0 else [False] * len(pts)
    tempos = [p[0] for p in pts]
    gps_v = {}
    for i, p in enumerate(pts):
        gps_v[int(p[0])] = (p[4] or 0.0) * 3.6
    for r in rows1:
        t = r[0]
        i = bisect.bisect_right(tempos, t + 0.5) - 1
        if i >= 0 and t + 0.5 - tempos[i] <= 3.0 and not esconder[i]:
            p = pts[i]
            r += [round(p[1], 6), round(p[2], 6), "" if p[3] is None else round(p[3], 1), round((p[4] or 0.0) * 3.6, 1)]
        else:
            r += ["", "", "", ""]
    # defasagem de tempo e razão de velocidades
    can_v = {r[0]: r[3] for r in rows1 if r[3] != "" and r[3] > 20}
    melhor = None
    for lag in range(-10, 11):
        difs = [abs(gps_v[t + lag] - v) for t, v in can_v.items() if (t + lag) in gps_v]
        if len(difs) >= 30:
            media = sum(difs) / len(difs)
            if melhor is None or media < melhor[0]:
                melhor = (media, lag, len(difs))
    if melhor is None:
        return None
    lag = melhor[1]
    razoes = sorted(gps_v[t + lag] / v for t, v in can_v.items() if (t + lag) in gps_v and v > 0)
    return lag, razoes[len(razoes) // 2], len(razoes)


def escolher_eventos(R, marcas, janela, limite):
    """Devolve lista de (t, rotulo, prioridade)."""
    ev = []
    rows = R.rows1
    # marcas (até 25, espaçadas)
    ms = list(marcas)
    if len(ms) > 25:
        passo = len(ms) / 25.0
        ms = [ms[int(i * passo)] for i in range(25)]
    for num, ep, hl, arq in ms:
        ev.append((ep, "marca%d" % num, 1))
    # anomalias de comunicação: agrupa em 20 s
    grupos = []
    for t, tipo, idb in sorted(R.anom):
        if grupos and t - grupos[-1][1] <= 20:
            grupos[-1][1] = t
            grupos[-1][2].append((tipo, idb))
        else:
            grupos.append([t, t, [(tipo, idb)]])
    grupos.sort(key=lambda g: -len(g[2]))
    for g in grupos[:8]:
        tipos = sorted({"%s-%s" % x for x in g[2]})[:2]
        ev.append(((g[0] + g[1]) / 2, "anomalia_" + "_".join(tipos), 0))
    # sinais derivados
    def espaco(candidatos, n, sep):
        escolhidos = []
        for val, t in candidatos:
            if all(abs(t - u) >= sep for _, u in escolhidos):
                escolhidos.append((val, t))
            if len(escolhidos) >= n:
                break
        return escolhidos
    vel = [(r[0], r[3]) for r in rows if r[3] != ""]
    acel = []
    for i in range(len(vel) - 2):
        if vel[i + 2][0] - vel[i][0] == 2:
            acel.append(((vel[i + 2][1] - vel[i][1]) / 2.0, vel[i + 1][0]))
    for val, t in espaco(sorted(acel, reverse=True), 4, 60):
        if val > 1.5:
            ev.append((t, "aceleracao_forte", 2))
    for val, t in espaco(sorted(acel), 4, 60):
        if val < -2.0:
            ev.append((t, "frenagem_forte", 2))
    rp = sorted(((r[6], r[0]) for r in rows if r[6] != ""), reverse=True)
    for val, t in espaco(rp, 3, 60):
        ev.append((t, "pico_rpm", 2))
    aq = [(r[10], r[0]) for r in rows if r[10] != ""]
    if aq:
        mx = max(aq)
        ev.append((mx[1], "agua_max", 2))
    trocas = []
    for x, y in zip(rows, rows[1:]):
        if x[9] != "" and y[9] != "" and x[9] != y[9] and y[0] - x[0] == 1 and (x[14] == 1 or y[14] == 1):
            trocas.append((y[6] if y[6] != "" else 0, y[0]))
    for val, t in espaco(sorted(trocas, reverse=True), 4, 30):
        ev.append((t, "troca_sob_carga", 2))
    ev.sort(key=lambda e: (e[2], e[0]))
    return ev[:limite]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pasta", help="pasta com os .LOG e o MARCAS.TXT (cartão SD)")
    ap.add_argument("--gpx", help="arquivo GPX gravado pelo telefone (opcional)")
    ap.add_argument("--gps-ocultar-km", type=float, default=0.0,
                    help="não incluir posições GPS nos primeiros e últimos N km (privacidade)")
    ap.add_argument("--saida", help="nome do zip de saída")
    ap.add_argument("--fuso", type=float, default=-3.0, help="fuso das horas locais (padrão -3)")
    ap.add_argument("--trechos", type=int, default=50, help="máximo de trechos brutos")
    ap.add_argument("--janela", type=float, default=10.0, help="segundos antes e depois de cada evento")
    ap.add_argument("--max-trechos-mb", type=float, default=80.0, help="limite dos trechos brutos, sem compactar")
    ap.add_argument("--sem-numpy", action="store_true", help="não usar numpy mesmo se estiver instalado")
    a = ap.parse_args()
    global np
    if a.sem_numpy:
        np = None

    arquivos = listar_logs(a.pasta)
    if not arquivos:
        log("Nenhum arquivo .LOG com quadros em %s" % a.pasta)
        return 1
    marcas, perdas_buf, perdas_hw, fechados, marcas_path = ler_marcas(a.pasta)
    log("%d arquivos de log, %d marcas. Lendo (isso leva alguns minutos para viagens longas)..." % (len(arquivos), len(marcas)))
    t0 = time.time()
    R = Resumo(arquivos, a.fuso)
    R.processar()
    log("Leitura concluída: %d quadros em %.0f s." % (R.total_quadros, time.time() - t0))
    if not R.rows1:
        log("Nenhum quadro válido.")
        return 1

    gpx_info = None
    cab = list(CABECALHO_1HZ)
    if a.gpx:
        pts = ler_gpx(a.gpx)
        log("GPX: %d pontos" % len(pts))
        gpx_info = juntar_gpx(R.rows1, pts, a.gps_ocultar_km)
        cab += ["gps_lat", "gps_lon", "gps_alt_m", "gps_vel_kmh"]

    # eventos e trechos
    eventos = escolher_eventos(R, marcas, a.janela, a.trechos)
    janelas = []
    for t, rot, prio in sorted(eventos, key=lambda e: e[0]):
        ini, fim = t - a.janela, t + a.janela
        if janelas and ini <= janelas[-1][1]:
            janelas[-1][1] = max(janelas[-1][1], fim)
            janelas[-1][2].append(rot)
        else:
            janelas.append([ini, fim, [rot]])
    trechos = []
    bruto = 0
    for i, (ini, fim, rots) in enumerate(janelas, 1):
        linhas = R.extrair(ini, fim)
        if not linhas:
            continue
        tam = sum(len(x) for x in linhas)
        if bruto + tam > a.max_trechos_mb * 1e6:
            log("Limite de trechos atingido (%.0f MB); os demais foram omitidos." % a.max_trechos_mb)
            break
        bruto += tam
        nome = "trechos/%02d_%s_%s.LOG" % (i, time.strftime("%H%M%S", time.gmtime(ini + a.fuso * 3600)),
                                          re.sub(r"[^A-Za-z0-9_+-]", "-", "+".join(rots))[:60])
        trechos.append((nome, b"".join(linhas), ini, fim, rots))

    # resumo de texto
    rows = R.rows1
    dur = len(rows)
    dist = sum(r[3] for r in rows if r[3] != "") / 3600.0
    vmax = max((r[4] for r in rows if r[4] != ""), default=0)
    rmax = max((r[6] for r in rows if r[6] != ""), default=0)
    ag = [r[10] for r in rows if r[10] != ""]
    marcha_s = defaultdict(int)
    for r in rows:
        if r[9] != "":
            marcha_s[r[9]] += 1
    a13 = [r[12] for r in rows if r[12] != ""]
    L = []
    L.append("RESUMO DA VIAGEM (script %s)" % VERSAO_SCRIPT)
    L.append("Gerado em %s UTC" % time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime()))
    L.append("")
    L.append("Arquivos de log: %d, quadros: %d, linhas inválidas: %d" % (len(arquivos), R.total_quadros, R.linhas_invalidas))
    for caminho, t_a, t_b, n in R.arqs_info:
        L.append("  %s: %s a %s (%d s), %d quadros" % (os.path.basename(caminho), hora_local(t_a, a.fuso), hora_local(t_b, a.fuso)[11:], int(t_b - t_a), n))
    L.append("Arquivos fechados corretamente (linha '# fechado' no MARCAS.TXT): %d de %d" % (fechados, len(arquivos)))
    L.append("Perdas informadas pelo logger: buffer %d, hardware %d" % (perdas_buf, perdas_hw))
    L.append("Marcas do botão: %d" % len(marcas))
    L.append("")
    L.append("Tempo com dados: %d s (%.1f h)" % (dur, dur / 3600.0))
    L.append("Distância pela velocidade do CAN: %.1f km, velocidade máxima %.1f km/h, rpm máximo %s" % (dist, vmax, rmax))
    if ag:
        L.append("Água: mín %d °C, máx %d °C; segundos acima de 95 °C: %d, de 100 °C: %d, de 105 °C: %d" % (
            min(ag), max(ag), sum(1 for x in ag if x > 95), sum(1 for x in ag if x > 100), sum(1 for x in ag if x > 105)))
    if a13:
        L.append("Bruto 13A byte 0 (candidato a temperatura do câmbio): mín %d, máx %d" % (min(a13), max(a13)))
    if marcha_s:
        L.append("Segundos por marcha estimada: " + ", ".join("%sª %d" % (k, marcha_s[k]) for k in sorted(marcha_s)))
    if gpx_info:
        L.append("GPS: deslocamento de tempo estimado %+d s (GPS menos CAN), razão de velocidade GPS/CAN %.3f (%d pontos)" % (
            gpx_info[0], gpx_info[1], gpx_info[2]))
    elif a.gpx:
        L.append("GPS: não foi possível comparar com a velocidade do CAN (poucos pontos em movimento).")
    L.append("")
    L.append("SAÚDE DO BARRAMENTO (totais)")
    L.append("ID    quadros  falhas_checksum  saltos_contador  atrasos  intervalo_max_ms")
    tot_bad = tot_jump = tot_late = 0
    for idb in sorted(R.saude_total):
        n, bad, jump, late, dtm = R.saude_total[idb]
        tot_bad += bad; tot_jump += jump; tot_late += late
        L.append("%-4s %9d %16d %16d %8d %17.1f" % (idb, n, bad, jump, late, dtm * 1000))
    L.append("Total: %d falhas de checksum, %d saltos de contador, %d atrasos" % (tot_bad, tot_jump, tot_late))
    if R.obd_pedidos or R.obd_resp:
        L.append("")
        L.append("CONSULTAS OBD DO LOGGER (firmware 0.3)")
        L.append("Pedidos: %d, respostas: %d (%s)" % (sum(R.obd_pedidos.values()), sum(R.obd_resp.values()),
                 ", ".join("ECU %s: %d" % (e, n) for e, n in sorted(R.obd_ecu.items()))))
        L.append("PID   nome              pedidos  respostas  mín      mediana  máx")
        for pid, nome, _ in OBD_PIDS:
            vals = sorted(v[0] for sg in R.obd.values() for p, v in sg.items() if p == pid)
            if not R.obd_pedidos.get(pid) and not vals:
                continue
            if vals:
                est = "%-8.2f %-8.2f %-8.2f" % (vals[0], vals[len(vals) // 2], vals[-1])
            else:
                est = "-"
            L.append("%02X    %-16s %8d %10d  %s" % (pid, nome, R.obd_pedidos.get(pid, 0), R.obd_resp.get(pid, 0), est))
    L.append("")
    L.append("TRECHOS BRUTOS: %d arquivos, %.1f MB sem compactar" % (len(trechos), bruto / 1e6))
    texto = "\n".join(L) + "\n"

    # eventos.csv
    ev_csv = io.StringIO()
    w = csv.writer(ev_csv)
    w.writerow(["t_inicio_utc", "t_fim_utc", "hora_local_inicio", "eventos", "arquivo"])
    for nome, _, ini, fim, rots in trechos:
        w.writerow(["%.1f" % ini, "%.1f" % fim, hora_local(ini, a.fuso), "+".join(rots), nome])

    um_hz = io.StringIO()
    w = csv.writer(um_hz)
    w.writerow(cab)
    w.writerows(rows)

    obd_csv = None
    if R.obd:
        obd_csv = io.StringIO()
        w = csv.writer(obd_csv)
        w.writerow(["t_utc", "hora_local"] + ["obd_" + nome for _, nome, _ in OBD_PIDS])
        for sg in sorted(R.obd):
            w.writerow([sg, hora_local(sg, a.fuso)] + [("%.3f" % R.obd[sg][pid][0]) if pid in R.obd[sg] else "" for pid, _, _ in OBD_PIDS])

    meta = {"script": VERSAO_SCRIPT, "arquivos": [os.path.basename(c) for c in arquivos], "quadros": R.total_quadros,
            "fuso_h": a.fuso, "numpy": np is not None, "gpx": bool(a.gpx), "trechos": len(trechos)}

    base = a.saida or ("resumo-viagem-%s.zip" % time.strftime("%Y%m%d-%H%M", time.gmtime(rows[0][0] + a.fuso * 3600)))
    with zipfile.ZipFile(base, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr("resumo.txt", texto)
        z.writestr("sinais_1hz.csv", um_hz.getvalue())
        z.writestr("bytes_por_minuto.csv", R.stats_csv.getvalue())
        z.writestr("saude_por_minuto.csv", R.saude_csv.getvalue())
        z.writestr("eventos.csv", ev_csv.getvalue())
        if obd_csv is not None:
            z.writestr("obd_1hz.csv", obd_csv.getvalue())
        z.writestr("meta.json", json.dumps(meta, indent=1))
        if marcas_path:
            z.write(marcas_path, "MARCAS.TXT")
        for nome, dados, _, _, _ in trechos:
            z.writestr(nome, dados)
    log("Pronto: %s (%.1f MB)" % (base, os.path.getsize(base) / 1e6))
    print(texto)
    return 0


if __name__ == "__main__":
    sys.exit(main())
