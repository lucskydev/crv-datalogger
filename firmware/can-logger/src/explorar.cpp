#include "explorar.h"

#include <string.h>

namespace explorar {

// Endereços candidatos para a sondagem de presença (pedido de F181, identificação de software). O 11 e o 1D já são conhecidos.
static const uint8_t CANDIDATAS[] = {0x10, 0x13, 0x15, 0x18, 0x1A, 0x28, 0x29, 0x2B, 0x40, 0x58, 0x5A, 0x60, 0x72};
// Já sabemos que respondem (testes com o ELM327): ficam na varredura desde o início.
static const uint8_t CONHECIDAS[] = {0x11, 0x1D};
// Sementes do monitor: blocos que o Car Scanner e o Honda OBD leram.
struct Semente {
    uint8_t ecu;
    uint16_t did;
};
static const Semente SEMENTES[] = {{0x11, 0x2610}, {0x11, 0x2612}, {0x11, 0x2660}, {0x1D, 0x2201}, {0x1D, 0x2221}};

static const uint16_t TOTAL = DID_FIM - DID_INI + 1;

uint32_t idPedido(uint8_t ecu) { return 0x18DA0000u | ((uint32_t)ecu << 8) | 0xF1u; }
bool ecuPermitida(uint8_t ecu) { return ecu >= 0x10 && ecu <= 0x7F; }
bool didPermitido(uint16_t did) {
    if (did == 0xF190) return false;  // VIN
    if (did == 0xF181 || did == 0xF112) return true;
    return did >= DID_INI && did <= DID_FIM;
}

bool montarPedido(uint8_t ecu, uint16_t did, uint8_t dados[8]) {
    if (!ecuPermitida(ecu) || !didPermitido(did)) return false;
    memset(dados, 0, 8);
    dados[0] = 0x03;
    dados[1] = 0x22;
    dados[2] = (uint8_t)(did >> 8);
    dados[3] = (uint8_t)(did & 0xFF);
    return true;
}

void montarFluxo(uint8_t dados[8]) {
    memset(dados, 0, 8);
    dados[0] = 0x30;
}

bool lerResposta(uint32_t id, bool estendido, bool remoto, uint8_t dlc, const uint8_t* d, Resp& r) {
    r.tipo = NADA;
    if (!estendido || remoto || dlc < 2) return false;
    if ((id & 0xFFFFFF00u) != 0x18DAF100u) return false;
    r.ecu = (uint8_t)(id & 0xFF);
    r.did = 0;
    r.nrc = 0;
    r.tam = 0;
    const uint8_t pci = d[0] >> 4;
    if (pci == 0) {  // quadro único
        const uint8_t n = d[0] & 0x0F;
        if (n >= 3 && dlc >= 4 && d[1] == 0x62) {
            r.tipo = POSITIVA_UNICA;
            r.did = (uint16_t)((d[2] << 8) | d[3]);
            r.tam = n;
            return true;
        }
        if (n == 3 && dlc >= 4 && d[1] == 0x7F && d[2] == 0x22) {
            r.tipo = NEGATIVA;
            r.nrc = d[3];
            return true;
        }
        return false;
    }
    if (pci == 1) {  // primeiro quadro
        if (dlc >= 5 && d[2] == 0x62) {
            r.tipo = POSITIVA_PRIMEIRO;
            r.tam = (uint16_t)(((d[0] & 0x0F) << 8) | d[1]);
            r.did = (uint16_t)((d[3] << 8) | d[4]);
            return true;
        }
        return false;
    }
    if (pci == 2) {
        r.tipo = CONSECUTIVO;
        return true;
    }
    return false;
}

// DIDs que responderam no passeio de 29/12/2026 (varredura 2000-27FF completa nas ECUs 11 e 1D)
static const Semente CONHECIDOS[] = {
    {0x11, 0x2600}, {0x11, 0x2601}, {0x11, 0x260F}, {0x11, 0x2610}, {0x11, 0x2611}, {0x11, 0x2612}, {0x11, 0x2613}, {0x11, 0x2620},
    {0x11, 0x2621}, {0x11, 0x2622}, {0x11, 0x2623}, {0x11, 0x2630}, {0x11, 0x2660}, {0x11, 0x2661}, {0x11, 0x2662}, {0x11, 0x2663},
    {0x11, 0x2664}, {0x11, 0x2665}, {0x11, 0x2668}, {0x11, 0x266F}, {0x11, 0x2670}, {0x11, 0x2671}, {0x11, 0x2678}, {0x11, 0x2679},
    {0x11, 0x267A}, {0x11, 0x267B}, {0x11, 0x267E}, {0x11, 0x267F}, {0x1D, 0x2200}, {0x1D, 0x2201}, {0x1D, 0x2211}, {0x1D, 0x2220},
    {0x1D, 0x2221}, {0x1D, 0x2230}, {0x1D, 0x2231}, {0x1D, 0x2240}, {0x1D, 0x2241}, {0x1D, 0x2242}, {0x1D, 0x2250}, {0x1D, 0x2251},
    {0x1D, 0x2252}, {0x1D, 0x2253}, {0x1D, 0x2254}, {0x1D, 0x2255}, {0x1D, 0x2256}, {0x1D, 0x22E0}, {0x1D, 0x22E1}, {0x1D, 0x22E2},
    {0x1D, 0x22E4}};
// Lidos em ritmo rápido: câmbio 2201 (marcha, rotações, ATF) e 2221 (seletor), motor 2610 e 2612
static const Semente RAPIDOS[] = {{0x1D, 0x2201}, {0x1D, 0x2221}, {0x11, 0x2610}, {0x11, 0x2612}};

Exploracao::Exploracao() : nEcus_(0), nMon_(0), monPos_(0), ecuPos_(0), cont_(0), sondaPos_(0), sondaIni_(0), sondando_(true) {
    varredura_ = true;
    posRapido_ = posLento_ = 0;
    memset(cur_, 0, sizeof cur_);
    memset(mon_, 0, sizeof mon_);
    for (uint8_t e : CONHECIDAS) adicionarEcu(e);
    for (const Semente& s : SEMENTES) adicionarMonitor(s.ecu, s.did, 0);
}

bool Exploracao::adicionarEcu(uint8_t ecu) {
    if (!ecuPermitida(ecu)) return false;
    for (int i = 0; i < nEcus_; i++)
        if (ecus_[i] == ecu) return false;
    if (nEcus_ >= MAX_ECUS) return false;
    ecus_[nEcus_] = ecu;
    cur_[nEcus_] = 0;
    nEcus_++;
    return true;
}

bool Exploracao::adicionarMonitor(uint8_t ecu, uint16_t did, uint16_t tam) {
    for (int i = 0; i < nMon_; i++) {
        if (mon_[i].ecu == ecu && mon_[i].did == did) {
            if (tam) mon_[i].tam = tam;
            return false;
        }
    }
    if (nMon_ >= MAX_MONITOR || !ecuPermitida(ecu) || !didPermitido(did)) return false;
    mon_[nMon_].ecu = ecu;
    mon_[nMon_].did = did;
    mon_[nMon_].tam = tam;
    mon_[nMon_].pedidos = mon_[nMon_].respostas = 0;
    mon_[nMon_].rapido = false;
    nMon_++;
    return true;
}

void Exploracao::modoMonitor() {
    varredura_ = false;
    nMon_ = 0;
    posRapido_ = posLento_ = 0;
    cont_ = 0;
    for (const Semente& c : CONHECIDOS) adicionarMonitor(c.ecu, c.did, 0);
    for (const Semente& r : RAPIDOS)
        for (int i = 0; i < nMon_; i++)
            if (mon_[i].ecu == r.ecu && mon_[i].did == r.did) mon_[i].rapido = true;
}

int Exploracao::proxIndice(bool rapido, int& pos) {
    for (int k = 1; k <= nMon_; k++) {
        const int i = (pos + k) % nMon_;
        if (mon_[i].rapido == rapido) {
            pos = i;
            return i;
        }
    }
    return -1;
}

bool Exploracao::proximoMonitor(Pedido& p) {
    if (nMon_ == 0) return false;
    cont_++;
    const bool vezLento = (cont_ % 5 == 0);  // 4 de 5 pedidos são dos DIDs rápidos
    int i = vezLento ? proxIndice(false, posLento_) : proxIndice(true, posRapido_);
    if (i < 0) i = vezLento ? proxIndice(true, posRapido_) : proxIndice(false, posLento_);
    if (i < 0) return false;
    p.ecu = mon_[i].ecu;
    p.did = mon_[i].did;
    p.origem = MONITOR;
    mon_[i].pedidos++;
    return true;
}

int Exploracao::percentual() const {
    if (!varredura_ || nEcus_ == 0) return 100;
    uint32_t soma = 0;
    for (int i = 0; i < nEcus_; i++) soma += cur_[i];
    return (int)((soma * 100ULL) / ((uint64_t)TOTAL * nEcus_));
}

bool Exploracao::proximo(uint32_t agoraMs, Pedido& p) {
    if (!varredura_) return proximoMonitor(p);
    // Sondagem de presença: no começo e depois a cada SONDA_MS
    if (!sondando_ && agoraMs - sondaIni_ >= SONDA_MS) {
        sondando_ = true;
        sondaPos_ = 0;
    }
    if (sondando_) {
        while (sondaPos_ < (int)sizeof CANDIDATAS) {
            const uint8_t e = CANDIDATAS[sondaPos_++];
            bool conhecida = false;
            for (int i = 0; i < nEcus_; i++)
                if (ecus_[i] == e) conhecida = true;
            if (conhecida) continue;
            p.ecu = e;
            p.did = 0xF181;
            p.origem = SONDA;
            return true;
        }
        sondando_ = false;
        sondaIni_ = agoraMs;
    }
    cont_++;
    // 2 de cada 3 pedidos são de varredura; 1 de cada 3, do monitor (se a varredura acabou, só monitor)
    const bool queroMonitor = nMon_ > 0 && (cont_ % 3 == 0 || varreduraCompleta());
    if (!queroMonitor && !varreduraCompleta()) {
        for (int k = 0; k < nEcus_; k++) {
            const int i = (ecuPos_ + k) % nEcus_;
            if (cur_[i] < TOTAL) {
                p.ecu = ecus_[i];
                p.did = (uint16_t)(DID_INI + cur_[i]);
                p.origem = VARREDURA;
                cur_[i]++;
                ecuPos_ = (i + 1) % nEcus_;
                return true;
            }
        }
    }
    if (nMon_ == 0) return false;
    monPos_ = (monPos_ + 1) % nMon_;
    p.ecu = mon_[monPos_].ecu;
    p.did = mon_[monPos_].did;
    p.origem = MONITOR;
    mon_[monPos_].pedidos++;
    return true;
}

void Remontagem::primeiro(const uint8_t d[8], uint16_t tam) {
    limpar();
    if (tam < 3 || tam - 3 > MAX) return;
    total_ = tam - 3;
    for (int i = 0; i < 3 && n_ < total_; i++) buf_[n_++] = d[5 + i];
    prox_ = 1;
    ativa_ = n_ < total_;
}

bool Remontagem::consecutivo(const uint8_t d[8]) {
    if (!ativa_) return false;
    if ((d[0] & 0x0F) != (prox_ & 0x0F)) {
        limpar();
        return false;
    }
    prox_++;
    for (int i = 1; i < 8 && n_ < total_; i++) buf_[n_++] = d[i];
    if (n_ >= total_) {
        ativa_ = false;
        return true;
    }
    return false;
}

int Patinacao::relacaoMil(uint8_t marcha) {
    static const int R[] = {2786, 1684, 1128, 773, 592};
    return (marcha >= 1 && marcha <= 5) ? R[marcha - 1] : 0;
}

void Patinacao::reiniciar() {
    marchaAnt_ = 0;
    desdeMarcha_ = acima_ = 0;
    desvio_ = pico_ = 0;
    valido_ = evento_ = contando_ = false;
    eventos_ = 0;
}

Patinacao::Evento Patinacao::atualizar(uint32_t ms, uint8_t marcha, uint16_t entrada, uint16_t saida) {
    if (marcha != marchaAnt_) {
        marchaAnt_ = marcha;
        desdeMarcha_ = ms;
        contando_ = false;
    }
    const int rel = relacaoMil(marcha);
    const bool ok = rel > 0 && saida >= 300 && entrada > 0 && (ms - desdeMarcha_) >= ESTAVEL_MS;
    Evento ev = NENHUM;
    if (!ok) {
        valido_ = false;
        desvio_ = 0;
        contando_ = false;
        if (evento_) {
            evento_ = false;
            ev = FIM;
        }
        return ev;
    }
    valido_ = true;
    desvio_ = (int)(((int64_t)entrada * 1000000LL) / ((int64_t)saida * rel)) - 1000;  // décimos de %
    const int ab = desvio_ < 0 ? -desvio_ : desvio_;
    if (!evento_) {
        if (ab > LIMITE_DECIMOS) {
            if (!contando_) {
                contando_ = true;
                acima_ = ms;
                pico_ = desvio_;
            }
            if ((desvio_ < 0 ? -desvio_ : desvio_) > (pico_ < 0 ? -pico_ : pico_)) pico_ = desvio_;
            if (ms - acima_ >= MIN_MS) {
                evento_ = true;
                eventos_++;
                ev = INICIO;
            }
        } else {
            contando_ = false;
        }
    } else {
        if (ab > (pico_ < 0 ? -pico_ : pico_)) pico_ = desvio_;
        if (ab <= SAIDA_DECIMOS) {
            evento_ = false;
            contando_ = false;
            ev = FIM;
        }
    }
    return ev;
}

}  // namespace explorar
