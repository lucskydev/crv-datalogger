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

    if (falhas == 0) printf("Tudo certo.\n");
    return falhas ? 1 : 0;
}
