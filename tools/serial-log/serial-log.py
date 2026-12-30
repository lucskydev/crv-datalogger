#!/usr/bin/env python3
"""Grava a saída serial do CRV Logger num arquivo de texto com data e hora em cada linha.

Uso:  python serial-log.py [--porta COM3] [--baud 115200] [--saida serial.txt] [--acertar-relogio]
Precisa de:  pip install pyserial
Feche o Monitor Serial do Arduino antes (só um programa usa a porta por vez).
Você pode digitar comandos no terminal (?  O0  H0  R80 ...) e apertar Enter; eles vão para o logger.
Ctrl+C encerra. Se o cabo sair, o script espera e reconecta sozinho.
"""
import argparse
import sys
import threading
import time
from datetime import datetime


def formatar_linha(texto, agora=None):
    """'[2026-12-30 01:05:00.123] texto' (sem quebra de linha no fim)."""
    agora = agora or datetime.now()
    return "[%s.%03d] %s" % (agora.strftime("%Y-%m-%d %H:%M:%S"), agora.microsecond // 1000, texto.rstrip("\r\n"))


def decodificar(bruto):
    return bruto.decode("utf-8", errors="replace")


def comando_relogio(epoch=None):
    """Comando T<epoch UTC> que acerta o RTC do logger."""
    return "T%d" % int(time.time() if epoch is None else epoch)


def nome_padrao(agora=None):
    agora = agora or datetime.now()
    return agora.strftime("serial-%Y%m%d-%H%M%S.txt")


def achar_porta():
    from serial.tools import list_ports
    portas = list(list_ports.comports())
    pistas = ("cp210", "ch340", "ch910", "usb serial", "silicon labs", "uart", "usb-serial")
    for p in portas:
        if any(x in ((p.description or "") + (p.manufacturer or "")).lower() for x in pistas):
            return p.device
    return portas[0].device if len(portas) == 1 else None


def abrir(porta, baud):
    import serial
    s = serial.Serial()
    s.port = porta
    s.baudrate = baud
    s.timeout = 0.5
    s.dtr = False  # evita reiniciar o ESP32 ao abrir a porta
    s.rts = False
    s.open()
    return s


def ler_teclado(fila_envio, parar):
    try:
        for linha in sys.stdin:
            fila_envio.append(linha.strip())
            if parar.is_set():
                break
    except Exception:
        pass


def principal(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--porta", help="ex.: COM3 ou /dev/ttyUSB0 (padrão: procura sozinho)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--saida", help="arquivo de saída (padrão: serial-AAAAMMDD-HHMMSS.txt)")
    ap.add_argument("--acertar-relogio", action="store_true", help="envia T<epoch> ao conectar, para acertar o relógio do logger")
    a = ap.parse_args(argv)

    porta = a.porta or achar_porta()
    if not porta:
        print("Não achei a porta. Rode de novo com --porta COM3 (veja o número no Gerenciador de Dispositivos).")
        return 2
    saida = a.saida or nome_padrao()
    print("Porta %s, %d baud. Gravando em %s. Ctrl+C para encerrar." % (porta, a.baud, saida))

    fila_envio = []
    parar = threading.Event()
    threading.Thread(target=ler_teclado, args=(fila_envio, parar), daemon=True).start()

    with open(saida, "a", encoding="utf-8", newline="\n") as arq:
        def registrar(txt):
            linha = formatar_linha(txt)
            arq.write(linha + "\n")
            arq.flush()
            print(linha)

        primeira = True
        try:
            while True:
                try:
                    s = abrir(porta, a.baud)
                except Exception as e:
                    registrar("# sem conexão (%s); tentando de novo em 2 s" % e)
                    time.sleep(2)
                    continue
                registrar("# conectado em %s" % porta)
                if a.acertar_relogio and primeira:
                    time.sleep(0.5)
                    s.write((comando_relogio() + "\n").encode())
                    registrar("# enviado %s" % comando_relogio())
                primeira = False
                resto = b""
                try:
                    while True:
                        while fila_envio:
                            cmd = fila_envio.pop(0)
                            s.write((cmd + "\n").encode())
                            registrar("# enviado: %s" % cmd)
                        dados = s.read(4096)
                        if not dados:
                            continue
                        resto += dados
                        while b"\n" in resto:
                            linha, resto = resto.split(b"\n", 1)
                            registrar(decodificar(linha))
                except Exception as e:
                    registrar("# conexão perdida (%s)" % e)
                    try:
                        s.close()
                    except Exception:
                        pass
                    time.sleep(2)
        except KeyboardInterrupt:
            registrar("# encerrado")
    parar.set()
    return 0


if __name__ == "__main__":
    sys.exit(principal())
