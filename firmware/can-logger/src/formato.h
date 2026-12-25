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

// Marcha estimada pela relação rpm/velocidade (câmbio automático de 5 marchas, CR-V EXL 2011).
// Relações de fábrica: 1ª 2,785; 2ª 1,684; 3ª 1,128; 4ª 0,772; 5ª 0,592; diferencial 4,5:1.
// Com pneu 225/65 R17 dá, em rpm por km/h: 92, 55, 37, 25,5 e 19,5. As fronteiras abaixo vêm dessas contas
// e dos dados do carro em 24/12/2026 (o escorregamento do conversor sobe a relação, então ficam acima do meio).
struct EstadoMarcha {
    char atual;        // última marcha estável ('1'..'5'), 0 se nenhuma
    char candidata;    // marcha que está sendo observada
    uint32_t desdeMs;  // desde quando a candidata se mantém
};

// seletor = byte 3 do ID 188 (01 = P, 02 = R, 04 = N, 08 = D).
// Devolve 'P', 'R', 'N', 'D' (parado em D), '1'..'5', ou 0 se não der para saber
// (seletor desconhecido, motor perto da marcha lenta, que desacopla o conversor, ou dados ausentes).
char marchaEstimada(EstadoMarcha& e, uint8_t seletor, float rpm, float kmh, uint32_t agoraMs);

}  // namespace formato
