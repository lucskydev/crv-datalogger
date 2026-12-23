// Funções puras do logger (sem Arduino), testáveis no PC: datas, BCD, linha candump -L e comando de hora.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace formato {

struct Data {
    int ano;
    uint8_t mes, dia, hora, minuto, segundo;
    uint8_t diaSemana;  // 0 = domingo
};

uint32_t epochDe(int ano, int mes, int dia, int hora, int minuto, int segundo);
void dataDeEpoch(uint32_t epoch, Data& d);

inline uint8_t bcdParaBin(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
inline uint8_t binParaBcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

// Escreve uma linha no formato do `candump -L`: "(1766479632.123456) can0 17C#0123456789ABCDEF\n".
// O buffer precisa de pelo menos 64 bytes. Devolve o tamanho (sem terminador).
size_t formatarQuadro(char* saida, uint64_t tempoUs, uint32_t id, bool estendido, bool remoto, uint8_t dlc,
                      const uint8_t* dados);

// Comando serial "T<epoch>" (segundos UTC). Aceita de 2025-01-01 a 2100-01-01.
bool lerComandoT(const char* texto, uint32_t* epoch);

// Nome de arquivo 8.3 (sem pasta): "DDHHMMSS.LOG" com a hora local.
void nomeArquivo(char* saida, size_t n, const Data& local, const char* extensao);

}  // namespace formato
