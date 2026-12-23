// g++ -std=c++11 -Wall -Wextra -I src test/test_formato.cpp src/formato.cpp -o /tmp/test_formato && /tmp/test_formato
#include <stdio.h>
#include <string.h>

#include "formato.h"

static int falhas = 0;
#define CHECA(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("FALHOU linha %d: %s\n", __LINE__, #c);        \
            falhas++;                                             \
        }                                                         \
    } while (0)

int main() {
    using namespace formato;

    // Datas
    CHECA(epochDe(2026, 12, 23, 8, 47, 12) == 1798015632u);
    CHECA(epochDe(2028, 2, 29, 23, 59, 59) == 1835481599u);
    CHECA(epochDe(1970, 1, 1, 0, 0, 0) == 0u);
    Data d;
    dataDeEpoch(1798015632u, d);
    CHECA(d.ano == 2026 && d.mes == 12 && d.dia == 23 && d.hora == 8 && d.minuto == 47 && d.segundo == 12);
    CHECA(d.diaSemana == 3);  // quarta-feira
    dataDeEpoch(1835481599u, d);
    CHECA(d.ano == 2028 && d.mes == 2 && d.dia == 29 && d.hora == 23 && d.minuto == 59 && d.segundo == 59);
    // Ida e volta em muitas datas
    for (uint32_t e = 1735689600u; e < 1735689600u + 4u * 366u * 86400u; e += 86399u) {
        dataDeEpoch(e, d);
        if (epochDe(d.ano, d.mes, d.dia, d.hora, d.minuto, d.segundo) != e) {
            CHECA(false);
            break;
        }
    }
    // Fuso: 08:47:12 UTC menos 3 h = 05:47:12 local
    dataDeEpoch(1798015632u - 10800u, d);
    CHECA(d.hora == 5 && d.minuto == 47 && d.dia == 23);

    // BCD
    CHECA(bcdParaBin(0x59) == 59 && binParaBcd(59) == 0x59 && binParaBcd(7) == 0x07);

    // Linha candump -L
    char b[80];
    const uint8_t dados[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    size_t n = formatarQuadro(b, 1798015632123456ULL, 0x17C, false, false, 8, dados);
    b[n] = 0;
    CHECA(strcmp(b, "(1798015632.123456) can0 17C#0123456789ABCDEF\n") == 0);
    n = formatarQuadro(b, 1798015632000007ULL, 0x18DAF111, true, false, 3, dados);
    b[n] = 0;
    CHECA(strcmp(b, "(1798015632.000007) can0 18DAF111#012345\n") == 0);
    n = formatarQuadro(b, 5000001ULL, 0x123, false, true, 0, dados);
    b[n] = 0;
    CHECA(strcmp(b, "(5.000001) can0 123#R\n") == 0);
    n = formatarQuadro(b, 5ULL, 0x005, false, false, 0, dados);
    b[n] = 0;
    CHECA(strcmp(b, "(0.000005) can0 005#\n") == 0);
    n = formatarQuadro(b, 1798015632999999ULL, 0x7FF, false, false, 12, dados);  // DLC inválido vira 8
    CHECA(n < 64);

    // Comando T
    uint32_t e = 0;
    CHECA(lerComandoT("T1798015632", &e) && e == 1798015632u);
    CHECA(lerComandoT("T1798015632\r\n", &e) && e == 1798015632u);
    CHECA(!lerComandoT("T", &e));
    CHECA(!lerComandoT("T123", &e));            // antes de 2025
    CHECA(!lerComandoT("T17980156x2", &e));
    CHECA(!lerComandoT("X1798015632", &e));
    CHECA(!lerComandoT("T99999999999", &e));

    // Nome de arquivo
    dataDeEpoch(1798015632u - 10800u, d);
    char nome[16];
    nomeArquivo(nome, sizeof nome, d, "LOG");
    CHECA(strcmp(nome, "23054712.LOG") == 0);

    if (falhas == 0) printf("Tudo certo.\n");
    return falhas ? 1 : 0;
}
