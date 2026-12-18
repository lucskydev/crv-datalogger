#pragma once
// Funções puras do protocolo SLCAN (Lawicel), sem dependência do Arduino: testáveis no PC.
#include <stddef.h>
#include <stdint.h>

namespace slcan {

struct Frame {
    uint32_t id = 0;
    bool ext = false;
    bool rtr = false;
    uint8_t dlc = 0;
    uint8_t data[8] = {0, 0, 0, 0, 0, 0, 0, 0};
};

// Monta a linha "tIIIDDD..\r" / "TIIIIIIIIDDD..\r" / "r.."/"R..", com 4 dígitos de tempo (ms) se comTempo.
// Devolve o tamanho escrito (com o \r final) ou 0 se não couber em cap (use cap >= 32).
size_t formatar(const Frame& f, char* out, size_t cap, bool comTempo, uint16_t tempoMs);

// Lê uma linha de comando de quadro (sem o \r). Só aceita o formato exato.
bool interpretar(const char* linha, size_t n, Frame& f);

// 'S0'..'S8' -> índice 0..8; -1 se inválido.
int indiceBitrate(char c);

}  // namespace slcan
