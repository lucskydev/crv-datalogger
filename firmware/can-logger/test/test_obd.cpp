// g++ -std=c++11 -Wall -Wextra -I src test/test_obd.cpp src/obd.cpp -o /tmp/test_obd && /tmp/test_obd
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "obd.h"

static int falhas = 0;
#define CHECA(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("FALHOU linha %d: %s\n", __LINE__, #c);        \
            falhas++;                                             \
        }                                                         \
    } while (0)

static bool perto(float a, float b, float tol = 0.01f) { return fabsf(a - b) <= tol; }

int main() {
    using namespace obd;

    // Só a lista permitida
    CHECA(pidPermitido(0x05) && pidPermitido(0x42) && pidPermitido(0x4A));
    CHECA(!pidPermitido(0x00) && !pidPermitido(0x07) && !pidPermitido(0x24) && !pidPermitido(0xFF));
    uint8_t q[8];
    CHECA(montarPedido(0x05, q));
    CHECA(q[0] == 2 && q[1] == 1 && q[2] == 5 && q[3] == 0 && q[7] == 0);
    CHECA(!montarPedido(0x07, q));  // LTFT não é declarada pelo carro
    CHECA(ID_PEDIDO == 0x18DB33F1u);

    // Leitura de respostas
    Resposta r;
    const uint8_t t05[8] = {3, 0x41, 0x05, 0x86, 0, 0, 0, 0};  // 0x86 = 134 -> 94 C
    CHECA(lerResposta(0x18DAF111, true, false, 8, t05, r));
    CHECA(r.ecu == 0x11 && r.pid == 0x05 && r.n == 1 && r.d[0] == 0x86);
    float v;
    const char* u;
    CHECA(decodificar(r, v, u) && perto(v, 94.0f) && strcmp(u, "C") == 0);
    CHECA(lerResposta(0x18DAF11D, true, false, 8, t05, r) && r.ecu == 0x1D);
    CHECA(!lerResposta(0x18DAF111, false, false, 8, t05, r));  // quadro de 11 bits
    CHECA(!lerResposta(0x18DB33F1, true, false, 8, t05, r));   // é um pedido, não resposta
    const uint8_t neg[8] = {3, 0x7F, 0x01, 0x12, 0, 0, 0, 0};  // resposta negativa
    CHECA(!lerResposta(0x18DAF111, true, false, 8, neg, r));
    const uint8_t curto[8] = {1, 0x41, 0, 0, 0, 0, 0, 0};
    CHECA(!lerResposta(0x18DAF111, true, false, 8, curto, r));
    CHECA(!lerResposta(0x18DAF111, true, true, 8, t05, r));  // remoto

    // Fórmulas
    struct C { uint8_t pid, a, b; float esperado; };
    const C casos[] = {
        {0x04, 0xFF, 0, 100.0f}, {0x04, 0x4D, 0, 30.2f},   {0x06, 0x80, 0, 0.0f},     {0x06, 0x90, 0, 12.5f},
        {0x0B, 35, 0, 35.0f},     {0x0C, 0x0A, 0xF0, 700.0f}, {0x0D, 90, 0, 90.0f},     {0x0E, 142, 0, 7.0f},
        {0x0F, 83, 0, 43.0f},     {0x10, 0x01, 0x04, 2.60f}, {0x11, 0x33, 0, 20.0f},    {0x1F, 0x01, 0x2C, 300.0f},
        {0x33, 92, 0, 92.0f},     {0x34, 0x80, 0x00, 1.0f},  {0x3C, 0x0F, 0xA0, 360.0f}, {0x42, 0x36, 0xB0, 14.0f},
        {0x49, 0xFF, 0, 100.0f},  {0x4A, 0x00, 0, 0.0f}};
    for (const C& c : casos) {
        Resposta x = {0x11, c.pid, 2, {c.a, c.b, 0, 0}};
        const bool ok = decodificar(x, v, u);
        CHECA(ok);
        if (ok && !perto(v, c.esperado, 0.2f)) {
            printf("PID %02X: %.3f != %.3f\n", c.pid, v, c.esperado);
            CHECA(false);
        }
    }
    Resposta falta = {0x11, 0x0C, 1, {0x0A, 0, 0, 0}};
    CHECA(!decodificar(falta, v, u));  // 0C precisa de 2 bytes
    Resposta desconhecido = {0x11, 0x07, 1, {1, 0, 0, 0}};
    CHECA(!decodificar(desconhecido, v, u));

    // Agenda: 20 pedidos por ciclo, só PIDs permitidos, ritmo de PIDs
    Agenda ag;
    int cont[256] = {0};
    for (int ciclo = 0; ciclo < 7; ciclo++)
        for (int i = 0; i < Agenda::PEDIDOS_POR_CICLO; i++) {
            const uint8_t p = ag.proximo();
            CHECA(pidPermitido(p));
            cont[p]++;
        }
    CHECA(cont[0x04] == 14 && cont[0x34] == 14 && cont[0x05] == 7 && cont[0x0E] == 7);  // 7 ciclos
    CHECA(cont[0x0F] == 2 && cont[0x42] == 2 && cont[0x0C] == 2 && cont[0x0D] == 2 && cont[0x33] == 2);
    int total = 0;
    for (int i = 0; i < 256; i++) total += cont[i];
    CHECA(total == 140);

    // Recuo para só escuta
    CHECA(!devoRecuar(0, 0, false, 0));
    CHECA(!devoRecuar(95, 50, false, 9));
    CHECA(devoRecuar(96, 0, false, 0));
    CHECA(devoRecuar(0, 96, false, 0));
    CHECA(devoRecuar(0, 0, true, 0));
    CHECA(devoRecuar(0, 0, false, 10));

    if (falhas == 0) printf("Tudo certo.\n");
    return falhas ? 1 : 0;
}
