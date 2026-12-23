#include "formato.h"

#include <stdio.h>
#include <string.h>

namespace formato {

// Algoritmos de data civil <-> dias desde 1970 (Howard Hinnant).
static int64_t diasDesdeCivil(int64_t y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civilDeDias(int64_t z, int& y, int& m, int& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t ano = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = (int)(doy - (153 * mp + 2) / 5 + 1);
    m = (int)(mp < 10 ? mp + 3 : mp - 9);
    y = (int)(ano + (m <= 2));
}

uint32_t epochDe(int ano, int mes, int dia, int hora, int minuto, int segundo) {
    const int64_t dias = diasDesdeCivil(ano, mes, dia);
    return (uint32_t)(dias * 86400 + hora * 3600 + minuto * 60 + segundo);
}

void dataDeEpoch(uint32_t epoch, Data& d) {
    const int64_t dias = epoch / 86400;
    const uint32_t resto = epoch % 86400;
    int a, m, dd;
    civilDeDias(dias, a, m, dd);
    d.ano = a;
    d.mes = (uint8_t)m;
    d.dia = (uint8_t)dd;
    d.hora = (uint8_t)(resto / 3600);
    d.minuto = (uint8_t)((resto % 3600) / 60);
    d.segundo = (uint8_t)(resto % 60);
    d.diaSemana = (uint8_t)((dias + 4) % 7);  // 1970-01-01 foi quinta-feira
}

size_t formatarQuadro(char* saida, uint64_t tempoUs, uint32_t id, bool estendido, bool remoto, uint8_t dlc,
                      const uint8_t* dados) {
    static const char H[] = "0123456789ABCDEF";
    char* p = saida;
    *p++ = '(';
    uint32_t seg = (uint32_t)(tempoUs / 1000000ULL);
    uint32_t us = (uint32_t)(tempoUs % 1000000ULL);
    char t[11];
    int n = 0;
    do {
        t[n++] = (char)('0' + seg % 10);
        seg /= 10;
    } while (seg);
    while (n) *p++ = t[--n];
    *p++ = '.';
    for (int i = 5; i >= 0; i--) {
        p[i] = (char)('0' + us % 10);
        us /= 10;
    }
    p += 6;
    memcpy(p, ") can0 ", 7);
    p += 7;
    const int digitos = estendido ? 8 : 3;
    for (int i = digitos - 1; i >= 0; i--) {
        p[i] = H[id & 0xF];
        id >>= 4;
    }
    p += digitos;
    *p++ = '#';
    if (remoto) {
        *p++ = 'R';
    } else {
        if (dlc > 8) dlc = 8;
        for (uint8_t i = 0; i < dlc; i++) {
            *p++ = H[dados[i] >> 4];
            *p++ = H[dados[i] & 0xF];
        }
    }
    *p++ = '\n';
    return (size_t)(p - saida);
}

bool lerComandoT(const char* texto, uint32_t* epoch) {
    if (!texto || texto[0] != 'T') return false;
    uint64_t v = 0;
    int n = 0;
    for (const char* c = texto + 1; *c && *c != '\r' && *c != '\n'; c++) {
        if (*c < '0' || *c > '9') return false;
        v = v * 10 + (uint64_t)(*c - '0');
        if (++n > 10) return false;
    }
    if (n == 0 || v < 1735689600ULL || v >= 4102444800ULL) return false;
    *epoch = (uint32_t)v;
    return true;
}

void nomeArquivo(char* saida, size_t n, const Data& l, const char* extensao) {
    snprintf(saida, n, "%02u%02u%02u%02u.%s", l.dia, l.hora, l.minuto, l.segundo, extensao);
}

}  // namespace formato
