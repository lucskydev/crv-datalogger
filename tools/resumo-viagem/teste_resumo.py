"""Teste sintético do resumo-viagem: gera um log candump com checksum Honda válido e confere o resumo."""
import importlib.util, json, os, subprocess, sys, tempfile, zipfile

AQUI = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(AQUI, "resumo-viagem.py")


def checksum(idhex, dados):
    soma = sum(int(c, 16) for c in idhex) + sum((b >> 4) + (b & 15) for b in dados)
    return (8 - soma) % 16


def quadro(t, idhex, dados):
    d = bytearray(dados)
    d[-1] = (d[-1] & 0xF0) | 0
    d[-1] |= checksum(idhex, d) if False else 0
    # ajusta o nibble baixo do último byte para fechar a soma em 8 (mod 16)
    d[-1] &= 0xF0
    d[-1] |= (8 - (sum(int(c, 16) for c in idhex) + sum((b >> 4) + (b & 15) for b in d))) % 16
    return "(%.6f) can0 %s#%s" % (t, idhex, d.hex().upper())


def main():
    with tempfile.TemporaryDirectory() as tmp:
        pasta = os.path.join(tmp, "cartao")
        os.mkdir(pasta)
        t0 = 1766646000
        linhas = []
        for i in range(600):  # 60 s a 10 Hz
            t = t0 + i / 10.0
            vel = int(5000 + i * 10)  # 0,01 km/h
            rpm = 1500 + i
            linhas.append(quadro(t, "158", [vel >> 8, vel & 255, 0, 0, vel >> 8, vel & 255, 0, 0]))
            linhas.append(quadro(t, "17C", [0, 0, rpm >> 8, rpm & 255, 0, 0, 0, 0]))
            linhas.append(quadro(t, "188", [0, 0, 0, 0x08, 0, 0, 0, 0]))
            linhas.append(quadro(t, "324", [130, 70, 0, 0, 0, 0, 0, 0]))
        with open(os.path.join(pasta, "24123456.log"), "w") as f:
            f.write("\n".join(linhas) + "\n")
        saida = os.path.join(tmp, "p.zip")
        r = subprocess.run([sys.executable, "-I", SCRIPT, pasta, "--saida", saida, "--sem-numpy"],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        z = zipfile.ZipFile(saida)
        nomes = set(z.namelist())
        for n in ("resumo.txt", "sinais_1hz.csv", "meta.json", "eventos.csv"):
            assert n in nomes, n
        assert "0 falhas de checksum" in r.stdout, r.stdout
        linhas_csv = z.read("sinais_1hz.csv").decode().strip().splitlines()
        assert len(linhas_csv) >= 55, len(linhas_csv)
        print("Tudo certo.")


if __name__ == "__main__":
    main()
