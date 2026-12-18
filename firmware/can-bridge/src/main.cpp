// Ponte CAN <-> USB para o ESP32 (protocolo SLCAN). Padrão: SÓ ESCUTA, nunca transmite no barramento.
// No Linux: slcand -l ... can0  (veja README.md).
#include <Arduino.h>
#include "driver/twai.h"
#include "slcan.h"

#ifndef CAN_TX
#define CAN_TX 25
#endif
#ifndef CAN_RX
#define CAN_RX 26
#endif
#ifndef PERMITIR_TX
#define PERMITIR_TX 0
#endif
#define VERSAO "0100"
#define LED_PIN 2
#define BAUD_USB 921600

static bool aberto = false;
static bool escuta = true;
static bool comTempo = false;
static int velocidade = 6;  // S6 = 500 kbit/s
static uint32_t descartados = 0;
static char linha[64];
static size_t nLinha = 0;

static bool escolherTempo(int s, twai_timing_config_t& t) {
#define ESCOLHER(M)                    \
    {                                  \
        twai_timing_config_t x = M;    \
        t = x;                         \
        return true;                   \
    }
    switch (s) {
        case 2: ESCOLHER(TWAI_TIMING_CONFIG_50KBITS())
        case 3: ESCOLHER(TWAI_TIMING_CONFIG_100KBITS())
        case 4: ESCOLHER(TWAI_TIMING_CONFIG_125KBITS())
        case 5: ESCOLHER(TWAI_TIMING_CONFIG_250KBITS())
        case 6: ESCOLHER(TWAI_TIMING_CONFIG_500KBITS())
        case 7: ESCOLHER(TWAI_TIMING_CONFIG_800KBITS())
        case 8: ESCOLHER(TWAI_TIMING_CONFIG_1MBITS())
        default: return false;  // S0 (10k) e S1 (20k) não existem neste driver
    }
#undef ESCOLHER
}

static bool abrir(bool somenteEscuta) {
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)CAN_TX, (gpio_num_t)CAN_RX,
                                                          somenteEscuta ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
    g.rx_queue_len = 256;
    g.tx_queue_len = 8;
    twai_timing_config_t t;
    if (!escolherTempo(velocidade, t)) return false;
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        return false;
    }
    return true;
}

static void fechar() {
    twai_stop();
    twai_driver_uninstall();
}

static void responder(bool ok) { Serial.write(ok ? '\r' : '\a'); }

static void enviarFlags() {
    uint8_t fl = 0;
    twai_status_info_t st;
    if (aberto && twai_get_status_info(&st) == ESP_OK) {
        if (st.rx_missed_count || st.rx_overrun_count) fl |= 0x08;
        if (st.rx_error_counter >= 96) fl |= 0x04;
        if (st.rx_error_counter >= 128) fl |= 0x20;
        if (st.bus_error_count) fl |= 0x80;
    }
    if (descartados) fl |= 0x01;
    char b[8];
    snprintf(b, sizeof b, "F%02X\r", fl);
    Serial.print(b);
}

static void comando(const char* s, size_t n) {
    if (n == 0) {
        responder(true);
        return;
    }
    switch (s[0]) {
        case 'S': {
            twai_timing_config_t t;
            const int i = (n == 2) ? slcan::indiceBitrate(s[1]) : -1;
            if (aberto || i < 0 || !escolherTempo(i, t)) {
                responder(false);
            } else {
                velocidade = i;
                responder(true);
            }
            break;
        }
        case 'O':
        case 'L':
            if (aberto) {
                responder(false);
                break;
            }
            escuta = (s[0] == 'L') || !PERMITIR_TX;
            if (abrir(escuta)) {
                aberto = true;
                descartados = 0;
                digitalWrite(LED_PIN, HIGH);
                responder(true);
            } else {
                responder(false);
            }
            break;
        case 'C':
            if (aberto) {
                fechar();
                aberto = false;
                digitalWrite(LED_PIN, LOW);
            }
            responder(true);
            break;
        case 'V': Serial.print("V" VERSAO "\r"); break;
        case 'v': Serial.print("v" VERSAO "\r"); break;
        case 'N': Serial.print("N0001\r"); break;
        case 'F': enviarFlags(); break;
        case 'Z':
            if (n == 2 && (s[1] == '0' || s[1] == '1')) {
                comTempo = (s[1] == '1');
                responder(true);
            } else {
                responder(false);
            }
            break;
        case 'M':
        case 'm': responder(true); break;  // filtros de aceitação: ignorados, aceita tudo
        case 't':
        case 'T':
        case 'r':
        case 'R': {
            slcan::Frame f;
            if (!aberto || escuta || !slcan::interpretar(s, n, f)) {
                responder(false);
                break;
            }
            twai_message_t m = {};
            m.identifier = f.id;
            m.extd = f.ext;
            m.rtr = f.rtr;
            m.data_length_code = f.dlc;
            for (uint8_t i = 0; i < f.dlc; i++) m.data[i] = f.data[i];
            if (twai_transmit(&m, pdMS_TO_TICKS(10)) == ESP_OK) {
                Serial.print(f.ext ? "Z\r" : "z\r");
            } else {
                responder(false);
            }
            break;
        }
        default: responder(false); break;
    }
}

static void lerComandos() {
    while (Serial.available() > 0) {
        const char c = static_cast<char>(Serial.read());
        if (c == '\r') {
            comando(linha, nLinha);
            nLinha = 0;
        } else if (c != '\n') {
            if (nLinha < sizeof(linha)) linha[nLinha++] = c;
            else nLinha = 0;  // linha longa demais: descarta
        }
    }
}

static void repassarQuadros() {
    twai_message_t m;
    char buf[40];
    for (int n = 0; n < 64 && twai_receive(&m, 0) == ESP_OK; n++) {
        slcan::Frame f;
        f.id = m.identifier;
        f.ext = m.extd;
        f.rtr = m.rtr;
        f.dlc = m.data_length_code > 8 ? 8 : m.data_length_code;
        for (uint8_t i = 0; i < f.dlc; i++) f.data[i] = m.data[i];
        const size_t len = slcan::formatar(f, buf, sizeof buf, comTempo, static_cast<uint16_t>(millis() % 60000));
        if (len == 0) continue;
        if (Serial.availableForWrite() >= static_cast<int>(len)) Serial.write(reinterpret_cast<uint8_t*>(buf), len);
        else descartados++;
    }
}

void setup() {
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);
    Serial.setRxBufferSize(512);
    Serial.setTxBufferSize(16384);
    Serial.begin(BAUD_USB);
}

void loop() {
    lerComandos();
    if (aberto) repassarQuadros();
    else delay(1);
}
