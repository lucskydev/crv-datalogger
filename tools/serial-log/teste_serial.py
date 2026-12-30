import os, sys, time
from datetime import datetime
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import importlib.util
spec = importlib.util.spec_from_file_location("serial_log", os.path.join(os.path.dirname(os.path.abspath(__file__)), "serial-log.py"))
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)

falhas = 0
def checa(c, msg):
    global falhas
    if not c:
        print("FALHOU:", msg); falhas += 1

d = datetime(2026, 12, 30, 1, 5, 0, 123456)
checa(m.formatar_linha("CAN estado=ok\r\n", d) == "[2026-12-30 01:05:00.123] CAN estado=ok", "formato da linha")
checa(m.decodificar(b"ok \xff\xfe fim") .startswith("ok "), "bytes inválidos não derrubam")
checa(m.comando_relogio(1798541625) == "T1798541625", "comando T")
checa(m.nome_padrao(d) == "serial-20261230-010500.txt", "nome do arquivo")
t = int(m.comando_relogio()[1:]); checa(abs(t - time.time()) < 3, "T usa a hora atual")
if falhas == 0: print("Tudo certo.")
sys.exit(1 if falhas else 0)
