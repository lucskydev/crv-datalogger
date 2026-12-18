// Teste no PC: g++ -std=c++11 -I src test/test_slcan.cpp src/slcan.cpp -o /tmp/test_slcan && /tmp/test_slcan
#include <cstdio>
#include <cstring>
#include "slcan.h"

static int falhas = 0;
#define CHECA(c) do { if (!(c)) { std::printf("FALHOU linha %d: %s\n", __LINE__, #c); falhas++; } } while (0)

int main() {
    char b[40];
    slcan::Frame f;
    // Quadro padrão
    f.id = 0x1A4; f.ext = false; f.dlc = 3; f.data[0] = 0x01; f.data[1] = 0xAB; f.data[2] = 0xFF;
    size_t n = slcan::formatar(f, b, sizeof b, false, 0);
    CHECA(n == 12 && std::memcmp(b, "t1A43" "01ABFF\r", 12) == 0);
    // Quadro estendido (OBD do CR-V: resposta 18DAF111), com tempo
    slcan::Frame g; g.id = 0x18DAF111; g.ext = true; g.dlc = 8;
    const uint8_t d[8] = {0x06, 0x41, 0x00, 0xBC, 0x3F, 0xA8, 0x13, 0x00};
    std::memcpy(g.data, d, 8);
    n = slcan::formatar(g, b, sizeof b, true, 0x1234);
    CHECA(n == 1 + 8 + 1 + 16 + 4 + 1 && std::memcmp(b, "T18DAF1118" "064100BC3FA81300" "1234\r", n) == 0);
    // RTR e DLC zero
    slcan::Frame r; r.id = 0x7DF; r.rtr = true; r.dlc = 2;
    n = slcan::formatar(r, b, sizeof b, false, 0);
    CHECA(n == 6 && std::memcmp(b, "r7DF2\r", 6) == 0);
    // Não cabe
    CHECA(slcan::formatar(g, b, 10, false, 0) == 0);
    // Interpretar (ida e volta)
    slcan::Frame x;
    CHECA(slcan::interpretar("T18DB33F1" "8" "0201000000000000", 9 + 1 + 16, x));
    CHECA(x.ext && x.id == 0x18DB33F1 && x.dlc == 8 && x.data[0] == 0x02 && x.data[1] == 0x01);
    CHECA(slcan::interpretar("t1A43" "01ABFF", 4 + 1 + 6, x) && x.id == 0x1A4 && x.dlc == 3 && x.data[2] == 0xFF);
    // Entradas inválidas
    CHECA(!slcan::interpretar("t1A43" "01AB", 9, x));      // dados faltando
    CHECA(!slcan::interpretar("t8003" "010203", 11, x));    // id padrão > 0x7FF
    CHECA(!slcan::interpretar("t1A49" "000000000000000000", 23, x));  // dlc 9
    CHECA(!slcan::interpretar("x1A40", 5, x));
    CHECA(!slcan::interpretar("t1G40", 5, x));
    // Bitrates
    CHECA(slcan::indiceBitrate('6') == 6 && slcan::indiceBitrate('9') == -1 && slcan::indiceBitrate('x') == -1);
    if (falhas == 0) std::printf("OK\n");
    return falhas ? 1 : 0;
}
