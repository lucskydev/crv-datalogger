#include "slcan.h"

namespace slcan {

static const char HEX[] = "0123456789ABCDEF";

static int valorHex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void escreverHex(char*& p, uint32_t v, int digitos) {
    for (int i = digitos - 1; i >= 0; i--) *p++ = HEX[(v >> (4 * i)) & 0xF];
}

size_t formatar(const Frame& f, char* out, size_t cap, bool comTempo, uint16_t tempoMs) {
    if (f.dlc > 8) return 0;
    const size_t dados = f.rtr ? 0 : f.dlc;
    const size_t tam = 1 + (f.ext ? 8 : 3) + 1 + 2 * dados + (comTempo ? 4 : 0) + 1;
    if (cap < tam) return 0;
    char* p = out;
    *p++ = f.ext ? (f.rtr ? 'R' : 'T') : (f.rtr ? 'r' : 't');
    escreverHex(p, f.id, f.ext ? 8 : 3);
    *p++ = HEX[f.dlc];
    for (size_t i = 0; i < dados; i++) escreverHex(p, f.data[i], 2);
    if (comTempo) escreverHex(p, tempoMs, 4);
    *p++ = '\r';
    return static_cast<size_t>(p - out);
}

bool interpretar(const char* s, size_t n, Frame& f) {
    if (n < 5) return false;
    const char c = s[0];
    if (c != 't' && c != 'T' && c != 'r' && c != 'R') return false;
    f = Frame();
    f.ext = (c == 'T' || c == 'R');
    f.rtr = (c == 'r' || c == 'R');
    const int dig = f.ext ? 8 : 3;
    if (n < static_cast<size_t>(1 + dig + 1)) return false;
    uint32_t id = 0;
    for (int i = 0; i < dig; i++) {
        const int v = valorHex(s[1 + i]);
        if (v < 0) return false;
        id = (id << 4) | static_cast<uint32_t>(v);
    }
    if (f.ext ? id > 0x1FFFFFFFu : id > 0x7FFu) return false;
    f.id = id;
    const int d = valorHex(s[1 + dig]);
    if (d < 0 || d > 8) return false;
    f.dlc = static_cast<uint8_t>(d);
    const size_t dados = f.rtr ? 0 : f.dlc;
    if (n != 1 + dig + 1 + 2 * dados) return false;
    for (size_t i = 0; i < dados; i++) {
        const int h = valorHex(s[2 + dig + 2 * i]);
        const int l = valorHex(s[3 + dig + 2 * i]);
        if (h < 0 || l < 0) return false;
        f.data[i] = static_cast<uint8_t>(h * 16 + l);
    }
    return true;
}

int indiceBitrate(char c) { return (c >= '0' && c <= '8') ? c - '0' : -1; }

}  // namespace slcan
