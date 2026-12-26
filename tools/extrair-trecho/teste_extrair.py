"""Teste sintético do extrair-trecho: 2 arquivos, janela cruzando a emenda, filtro de IDs."""
import os, subprocess, sys, tempfile, zipfile, datetime

AQUI = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(AQUI, "extrair-trecho.py")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        base = datetime.datetime(2026, 12, 26, 13, 0, 0, tzinfo=datetime.timezone.utc).timestamp()  # 10:00 local (-3)
        for nome, ini in (("26100000.LOG", 0), ("26100130.LOG", 90)):
            with open(os.path.join(tmp, nome), "w") as f:
                for i in range(900):  # 90 s a 10 Hz
                    t = base + ini + i / 10.0
                    f.write("(%.6f) can0 164#0400000016000099\n" % t)
                    f.write("(%.6f) can0 158#0000000000000000\n" % t)
        saida = os.path.join(tmp, "o.zip")
        r = subprocess.run([sys.executable, "-I", SCRIPT, tmp, "--inicio", "10:01:20", "--fim", "10:01:40",
                            "--ids", "164", "--saida", saida], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        z = zipfile.ZipFile(saida)
        lin = z.read([n for n in z.namelist() if n.endswith(".LOG")][0]).decode().strip().splitlines()
        assert all(" 164#" in l for l in lin), "filtro de ID falhou"
        ts = [float(l[1:l.index(")")]) for l in lin]
        assert abs(ts[0] - (base + 80)) < 0.11 and abs(ts[-1] - (base + 100)) < 0.11, (ts[0] - base, ts[-1] - base)
        assert len(lin) == 201, len(lin)  # 80,0 .. 100,0 inclusive, atravessando a emenda em 90 s
        print("Tudo certo.")


if __name__ == "__main__":
    main()
