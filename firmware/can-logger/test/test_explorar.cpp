// g++ -std=c++11 -Wall -Wextra -I src test/test_explorar.cpp src/explorar.cpp -o /tmp/test_explorar && /tmp/test_explorar
#include <stdio.h>
#include <string.h>

#include "explorar.h"

static int falhas = 0;
#define CHECA(c)                                           \
    do {                                                   \
        if (!(c)) {                                        \
            printf("FALHOU linha %d: %s\n", __LINE__, #c); \
            falhas++;                                      \
        }                                                  \
    } while (0)

int main() {
    using namespace explorar;
    uint8_t q[8];
    CHECA(idPedido(0x11) == 0x18DA11F1u && idPedido(0x1D) == 0x18DA1DF1u);
    CHECA(montarPedido(0x11, 0x2610, q) && q[0] == 3 && q[1] == 0x22 && q[2] == 0x26 && q[3] == 0x10 && q[7] == 0);
    CHECA(!montarPedido(0xF1, 0x2610, q));       // nunca o endereço do testador
    CHECA(!montarPedido(0x11, 0xF190, q));       // VIN proibido
    CHECA(!montarPedido(0x11, 0x2800, q) && !montarPedido(0x11, 0x1FFF, q) && !montarPedido(0x11, 0x0101, q));
    CHECA(montarPedido(0x1D, 0xF181, q) && montarPedido(0x1D, 0xF112, q));
    montarFluxo(q);
    CHECA(q[0] == 0x30 && q[1] == 0 && q[2] == 0);

    Resp r;
    const uint8_t pu[8] = {0x05, 0x62, 0x20, 0x14, 0x7B, 0x01, 0, 0};
    CHECA(lerResposta(0x18DAF111, true, false, 8, pu, r) && r.tipo == POSITIVA_UNICA && r.ecu == 0x11 && r.did == 0x2014 && r.tam == 5);
    const uint8_t pp[8] = {0x10, 0x39, 0x62, 0x26, 0x62, 0x3F, 0x00, 0x30};
    CHECA(lerResposta(0x18DAF111, true, false, 8, pp, r) && r.tipo == POSITIVA_PRIMEIRO && r.did == 0x2662 && r.tam == 0x39);
    const uint8_t ng[8] = {0x03, 0x7F, 0x22, 0x31, 0, 0, 0, 0};
    CHECA(lerResposta(0x18DAF11D, true, false, 8, ng, r) && r.tipo == NEGATIVA && r.nrc == 0x31 && r.ecu == 0x1D);
    const uint8_t cs[8] = {0x21, 1, 2, 3, 4, 5, 6, 7};
    CHECA(lerResposta(0x18DAF111, true, false, 8, cs, r) && r.tipo == CONSECUTIVO);
    const uint8_t st[8] = {0x03, 0x41, 0x05, 0x50, 0, 0, 0, 0};  // resposta do serviço 01: não é nossa
    CHECA(!lerResposta(0x18DAF111, true, false, 8, st, r));
    CHECA(!lerResposta(0x18DAF111, false, false, 8, pu, r));     // 11 bits
    CHECA(!lerResposta(0x18DB33F1, true, false, 8, pu, r));

    // Varredura completa: percorre todos os DIDs de cada ECU, sem repetir, e termina
    Exploracao e;
    CHECA(e.numEcus() == 2 && e.numMonitor() == 5);
    static uint8_t visto[2][2048];
    memset(visto, 0, sizeof visto);
    int semMon = 0, mon = 0, sondas = 0;
    uint32_t t = 0;
    Pedido p;
    for (int i = 0; i < 20000 && !e.varreduraCompleta(); i++, t += 80) {
        CHECA(e.proximo(t, p));
        CHECA(ecuPermitida(p.ecu) && didPermitido(p.did));
        if (p.origem == VARREDURA) {
            const int k = p.ecu == 0x11 ? 0 : 1;
            CHECA(p.ecu == 0x11 || p.ecu == 0x1D);
            CHECA(visto[k][p.did - DID_INI] == 0);
            visto[k][p.did - DID_INI] = 1;
            semMon++;
        } else if (p.origem == MONITOR) {
            mon++;
        } else {
            sondas++;
        }
    }
    CHECA(e.varreduraCompleta());
    CHECA(semMon == 2 * 2048);
    CHECA(sondas >= 13 && sondas % 13 == 0);
    CHECA(mon > 1000 && mon < 2500);  // ~1 em 3 pedidos
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 2048; i++) CHECA(visto[k][i] == 1);

    // Depois da varredura só monitor (e sondas a cada 3 min)
    int so = 0;
    for (int i = 0; i < 100; i++, t += 80) {
        CHECA(e.proximo(t, p));
        if (p.origem == MONITOR) so++;
    }
    CHECA(so >= 99);

    // Descoberta: ECU nova entra na varredura, DID novo entra no monitor sem duplicar
    CHECA(e.adicionarEcu(0x28) && !e.adicionarEcu(0x28) && !e.adicionarEcu(0xF1));
    CHECA(e.numEcus() == 3 && !e.varreduraCompleta());
    CHECA(e.adicionarMonitor(0x11, 0x2014, 20) && !e.adicionarMonitor(0x11, 0x2014, 20) && e.numMonitor() == 6);
    CHECA(!e.adicionarMonitor(0x11, 0xF190, 0));
    bool viu28 = false;
    for (int i = 0; i < 10; i++, t += 80) {
        e.proximo(t, p);
        if (p.origem == VARREDURA && p.ecu == 0x28 && p.did == DID_INI) viu28 = true;
    }
    CHECA(viu28);
    // limite do monitor
    for (int i = 0; i < 100; i++) e.adicionarMonitor(0x11, (uint16_t)(0x2100 + i), 0);
    CHECA(e.numMonitor() == MAX_MONITOR);

    // ---- Modo monitor (0.5)
    {
        Exploracao m;
        m.modoMonitor();
        CHECA(!m.emVarredura() && m.varreduraCompleta() && m.percentual() == 100);
        CHECA(m.numMonitor() == 49);
        int rap = 0, len = 0;
        uint8_t cont[49] = {0};
        for (int i = 0; i < 500; i++) {
            Pedido q;
            CHECA(m.proximo((uint32_t)i * 50, q));
            CHECA(q.origem == MONITOR && didPermitido(q.did) && ecuPermitida(q.ecu));
            const bool r = (q.ecu == 0x1D && (q.did == 0x2201 || q.did == 0x2221)) || (q.ecu == 0x11 && (q.did == 0x2610 || q.did == 0x2612));
            if (r) rap++; else len++;
            for (int k = 0; k < m.numMonitor(); k++)
                if (m.monEcu(k) == q.ecu && m.monDid(k) == q.did) cont[k]++;
        }
        CHECA(rap == 400 && len == 100);
        for (int k = 0; k < 49; k++) CHECA(cont[k] > 0);  // todos são lidos, os rápidos mais vezes
    }

    // ---- Remontagem do bloco 2201 do câmbio (39 bytes = 62 22 01 + 36)
    {
        uint8_t pl[36];
        for (int i = 0; i < 36; i++) pl[i] = (uint8_t)(100 + i);
        uint8_t f[8] = {0x10, 39, 0x62, 0x22, 0x01, pl[0], pl[1], pl[2]};
        Remontagem rm;
        rm.primeiro(f, 39);
        CHECA(rm.ativa());
        int idx = 3, seq = 1;
        bool fim = false;
        while (idx < 36) {
            uint8_t c[8] = {(uint8_t)(0x20 | (seq & 15))};
            for (int i = 1; i < 8; i++) c[i] = idx < 36 ? pl[idx++] : 0xFF;
            seq++;
            fim = rm.consecutivo(c);
        }
        CHECA(fim && rm.tamanho() == 36 && memcmp(rm.dados(), pl, 36) == 0);
        // sequência errada cancela
        rm.primeiro(f, 39);
        uint8_t ruim[8] = {0x23, 1, 2, 3, 4, 5, 6, 7};
        CHECA(!rm.consecutivo(ruim) && !rm.ativa());
        // maior que o buffer
        rm.primeiro(f, 200);
        CHECA(!rm.ativa());
    }

    // ---- Patinação
    {
        Patinacao pt;
        uint32_t t = 0;
        // 3ª marcha normal: entrada = 1,128 x saída
        for (int i = 0; i < 40; i++, t += 250) CHECA(pt.atualizar(t, 3, (uint16_t)(1128 * 2000 / 1000), 2000) == Patinacao::NENHUM);
        CHECA(pt.valido() && pt.desvioDecimos() >= -2 && pt.desvioDecimos() <= 2 && !pt.emEvento());
        // patinando 8% por 1 s
        Patinacao::Evento ev = Patinacao::NENHUM;
        int inicios = 0, fins = 0;
        for (int i = 0; i < 4; i++, t += 250) { ev = pt.atualizar(t, 3, (uint16_t)(2256 * 1.08), 2000); if (ev == Patinacao::INICIO) inicios++; }
        CHECA(inicios == 1 && pt.emEvento() && pt.picoDecimos() > 70 && pt.eventos() == 1);
        for (int i = 0; i < 4; i++, t += 250) { ev = pt.atualizar(t, 3, 2256, 2000); if (ev == Patinacao::FIM) fins++; }
        CHECA(fins == 1 && !pt.emEvento());
        // troca de marcha: 1 s de carência, sem evento mesmo com razão errada
        CHECA(pt.atualizar(t, 4, 4000, 2000) == Patinacao::NENHUM && !pt.valido());
        t += 500;
        CHECA(pt.atualizar(t, 4, 4000, 2000) == Patinacao::NENHUM && !pt.valido());
        // pico curto (<500 ms) não gera evento
        Patinacao pc;
        t = 0;
        for (int i = 0; i < 10; i++, t += 250) pc.atualizar(t, 2, 3368, 2000);
        CHECA(pc.atualizar(t, 2, 3700, 2000) == Patinacao::NENHUM);
        t += 250;
        CHECA(pc.atualizar(t, 2, 3368, 2000) == Patinacao::NENHUM && pc.eventos() == 0);
        // saída baixa ou marcha 0: inválido
        CHECA(pc.atualizar(t + 5000, 0, 800, 100) == Patinacao::NENHUM && !pc.valido());
    }

    if (falhas == 0) printf("Tudo certo.\n");
    return falhas ? 1 : 0;
}
