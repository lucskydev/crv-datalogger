#include "obd.h"

#include <string.h>

namespace obd {

static const uint8_t PERMITIDOS[] = {0x04, 0x05, 0x06, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x1F, 0x33, 0x34, 0x3C, 0x42, 0x49, 0x4A};

bool pidPermitido(uint8_t pid) {
    for (size_t i = 0; i < sizeof PERMITIDOS; i++)
        if (PERMITIDOS[i] == pid) return true;
    return false;
}

bool montarPedido(uint8_t pid, uint8_t dados[8]) {
    if (!pidPermitido(pid)) return false;
    memset(dados, 0, 8);
    dados[0] = 0x02;  // 2 bytes úteis
    dados[1] = 0x01;  // serviço 01
    dados[2] = pid;
    return true;
}

static uint8_t bytesEsperados(uint8_t pid) {
    switch (pid) {
        case 0x0C: case 0x10: case 0x1F: case 0x34: case 0x3C: case 0x42: return 2;
        default: return 1;
    }
}

bool lerResposta(uint32_t id, bool estendido, bool remoto, uint8_t dlc, const uint8_t* dados, Resposta& r) {
    if (!estendido || remoto || dlc < 3) return false;
    if ((id & 0xFFFFFF00u) != 0x18DAF100u) return false;
    const uint8_t tam = dados[0];
    if (tam < 2 || tam > 7 || dados[1] != 0x41) return false;
    r.ecu = (uint8_t)(id & 0xFF);
    r.pid = dados[2];
    uint8_t n = (uint8_t)(tam - 2);
    if (n > 4) n = 4;
    if ((uint8_t)(3 + n) > dlc) n = (uint8_t)(dlc - 3);
    r.n = n;
    memset(r.d, 0, sizeof r.d);
    for (uint8_t i = 0; i < n; i++) r.d[i] = dados[3 + i];
    return true;
}

bool decodificar(const Resposta& r, float& v, const char*& u) {
    if (r.n < bytesEsperados(r.pid)) return false;
    const float A = r.d[0];
    const float AB = (float)(r.d[0] * 256 + r.d[1]);
    switch (r.pid) {
        case 0x04: v = A * 100.0f / 255.0f; u = "%"; return true;               // carga calculada do motor
        case 0x05: v = A - 40.0f; u = "C"; return true;                          // líquido de arrefecimento
        case 0x06: v = (A - 128.0f) * 100.0f / 128.0f; u = "%"; return true;     // correção de mistura de curto prazo
        case 0x0B: v = A; u = "kPa"; return true;                                // pressão do coletor
        case 0x0C: v = AB / 4.0f; u = "rpm"; return true;
        case 0x0D: v = A; u = "km/h"; return true;
        case 0x0E: v = A / 2.0f - 64.0f; u = "graus"; return true;               // avanço de ignição
        case 0x0F: v = A - 40.0f; u = "C"; return true;                          // ar de admissão
        case 0x10: v = AB / 100.0f; u = "g/s"; return true;                      // MAF
        case 0x11: v = A * 100.0f / 255.0f; u = "%"; return true;                // borboleta
        case 0x1F: v = AB; u = "s"; return true;                                 // tempo desde a partida
        case 0x33: v = A; u = "kPa"; return true;                                // pressão barométrica
        case 0x34: v = AB / 32768.0f; u = "lambda"; return true;                 // sensor A/F (razão equivalente)
        case 0x3C: v = AB / 10.0f - 40.0f; u = "C"; return true;                 // temperatura do catalisador
        case 0x42: v = AB / 1000.0f; u = "V"; return true;                       // tensão do módulo
        case 0x49: v = A * 100.0f / 255.0f; u = "%"; return true;                // pedal D
        case 0x4A: v = A * 100.0f / 255.0f; u = "%"; return true;                // pedal E
        default: return false;
    }
}

// 18 posições fixas por ciclo (cada PID rápido 2 vezes, 05 e 0E uma vez) + 2 posições que rodam pelos PIDs lentos.
static const uint8_t CICLO[18] = {0x04, 0x11, 0x49, 0x4A, 0x0B, 0x10, 0x06, 0x34, 0x05, 0x04, 0x11, 0x49, 0x4A, 0x0B, 0x10, 0x06, 0x34, 0x0E};
static const uint8_t LENTOS[] = {0x0F, 0x42, 0x33, 0x3C, 0x1F, 0x0C, 0x0D};

uint8_t Agenda::proximo() {
    uint8_t pid;
    // posições 0-8 e 10-18 são fixas; 9 e 19 pegam o próximo PID lento
    if (pos_ == 9 || pos_ == 19) {
        pid = LENTOS[lento_];
        lento_ = (uint8_t)((lento_ + 1) % sizeof LENTOS);
    } else {
        pid = CICLO[pos_ < 9 ? pos_ : pos_ - 1];
    }
    pos_ = (uint8_t)((pos_ + 1) % PEDIDOS_POR_CICLO);
    return pid;
}

bool devoRecuar(uint32_t contTx, uint32_t contRx, bool barramentoCaido, uint32_t falhasNaJanela) {
    return barramentoCaido || contTx >= 96 || contRx >= 96 || falhasNaJanela >= 10;
}

}  // namespace obd
