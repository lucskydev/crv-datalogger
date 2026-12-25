// Logger CAN autônomo para o CR-V: ESP32 + SN65HVD230 + microSD + RTC DS3231 + OLED + botão.
// SÓ ESCUTA o barramento (TWAI em modo listen-only): nunca transmite.
// Grava em texto no formato do `candump -L`, uma linha por quadro, com hora UTC do RTC.
//
// Fluxo: tarefa CAN (núcleo 1) -> buffer de mensagens de ~96 KB -> tarefa SD (núcleo 0) -> cartão.
// O buffer absorve as pausas de 100-200 ms que cartões SD fazem de vez em quando.
#include <Arduino.h>
#include <ctype.h>
#include <SD.h>
#include <SPI.h>
#include <U8x8lib.h>
#include <Wire.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/twai.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/queue.h"
#include "formato.h"

#define VERSAO "0.2.0"
#define VERSAO_TELA "v0.2"

#ifndef CAN_TX
#define CAN_TX 25
#endif
#ifndef CAN_RX
#define CAN_RX 26
#endif
#ifndef FUSO_SEG
#define FUSO_SEG (-10800)
#endif

static const int PIN_SD_SCK = 18;
static const int PIN_SD_MISO = 19;
static const int PIN_SD_MOSI = 23;
static const int PIN_SD_CS = 5;
static const int PIN_SDA = 21;
static const int PIN_SCL = 22;
static const int PIN_BOTAO = 4;

static const uint8_t ENDERECO_RTC = 0x68;
static const size_t TAMANHO_ANEL = 96 * 1024;   // ~1,4 s de tráfego a 1500 quadros/s
static const size_t LOTE_MIN = 2048;            // grava no cartão quando juntar isto...
static const uint32_t LOTE_MAX_MS = 200;        // ...ou depois deste tempo
static const size_t LOTE_TAM = 8192;
static const uint32_t SYNC_MS = 1000;           // fsync: no máximo 1 s de dados em risco se tirarem da tomada
static const uint32_t SILENCIO_FECHA_MS = 10000;  // barramento ocioso por 10 s: fecha o arquivo
// "Barramento acordado" = pelo menos 30 quadros em 100 ms (300/s). Com a chave desligada o CR-V ainda manda
// só o quadro 1DC a 50/s por minutos; isso conta como ocioso (visto no teste de 24/12).
static const uint32_t JANELA_MS = 100;
static const uint32_t LIMIAR_JANELA = 30;
static const uint32_t HORA_MINIMA = 1735689600u;  // 2025-01-01: antes disso o RTC é considerado sem hora

#ifdef OLED_SH1106
static U8X8_SH1106_128X64_NONAME_HW_I2C oled(U8X8_PIN_NONE);
#else
static U8X8_SSD1306_128X64_NONAME_HW_I2C oled(U8X8_PIN_NONE);
#endif

// ---------- estado compartilhado ----------
static MessageBufferHandle_t anel = nullptr;
static QueueHandle_t filaMarcas = nullptr;
struct Marca {
    uint32_t numero;
    uint64_t tempoUs;
};

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t deslocUs = 0;  // epoch_us - esp_timer
static volatile bool horaValida = false;

static volatile uint32_t quadrosTotal = 0;
static volatile uint32_t perdasAnel = 0;
static volatile uint32_t perdasHw = 0;
static volatile uint32_t ultimoQuadroMs = 0;
static volatile bool canOk = false;

// Últimos valores lidos dos quadros do carro (só leitura; atualizados na tarefa CAN)
static volatile uint16_t sinalVel = 0;     // ID 158 bytes 0-1, em 0,01 km/h
static volatile uint16_t sinalRpm = 0;     // ID 17C bytes 2-3
static volatile uint8_t sinalSeletor = 0;  // ID 188 byte 3 (01 P, 02 R, 04 N, 08 D)
static volatile uint8_t sinalAgua = 0;     // ID 324 byte 0, menos 40 = °C
static volatile uint32_t msVel = 0, msRpm = 0, msSeletor = 0, msAgua = 0;
static const uint32_t SINAL_VALIDO_MS = 1500;  // sem atualização por mais que isso: dado desconhecido

static volatile bool sdOk = false;
static volatile uint32_t sdErros = 0;
static volatile uint32_t sdMB = 0;
static volatile uint32_t tamanhoArq = 0;
static volatile uint32_t quadrosArq = 0;
static char nomeArq[16] = "";  // vazio = nenhum arquivo aberto
static volatile uint32_t marcas = 0;

// ---------- hora ----------
static uint64_t agoraUs() {
    int64_t d;
    portENTER_CRITICAL(&mux);
    d = deslocUs;
    portEXIT_CRITICAL(&mux);
    return (uint64_t)(esp_timer_get_time() + d);
}

// Faz "agora" valer epoch.000000 neste instante.
static void definirHora(uint32_t epoch, bool valida) {
    const int64_t d = (int64_t)epoch * 1000000LL - esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    deslocUs = d;
    portEXIT_CRITICAL(&mux);
    horaValida = valida;
}

static bool rtcLer(uint32_t& epoch, bool& perdeuHora) {
    Wire.beginTransmission(ENDERECO_RTC);
    Wire.write((uint8_t)0x00);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom((int)ENDERECO_RTC, 7) != 7) return false;
    uint8_t r[7];
    for (int i = 0; i < 7; i++) r[i] = Wire.read();
    Wire.beginTransmission(ENDERECO_RTC);
    Wire.write((uint8_t)0x0F);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom((int)ENDERECO_RTC, 1) != 1) return false;
    perdeuHora = (Wire.read() & 0x80) != 0;  // OSF: o oscilador parou, a hora não é confiável
    const int seg = formato::bcdParaBin(r[0] & 0x7F);
    const int min = formato::bcdParaBin(r[1] & 0x7F);
    const int hor = formato::bcdParaBin(r[2] & 0x3F);
    const int dia = formato::bcdParaBin(r[4] & 0x3F);
    const int mes = formato::bcdParaBin(r[5] & 0x1F);
    const int ano = 2000 + formato::bcdParaBin(r[6]);
    if (mes < 1 || mes > 12 || dia < 1 || dia > 31 || hor > 23 || min > 59 || seg > 59) {
        perdeuHora = true;
        epoch = 0;
        return true;
    }
    epoch = formato::epochDe(ano, mes, dia, hor, min, seg);
    return true;
}

static bool rtcEscrever(uint32_t epoch) {
    formato::Data d;
    formato::dataDeEpoch(epoch, d);
    Wire.beginTransmission(ENDERECO_RTC);
    Wire.write((uint8_t)0x00);
    Wire.write(formato::binParaBcd(d.segundo));
    Wire.write(formato::binParaBcd(d.minuto));
    Wire.write(formato::binParaBcd(d.hora));  // bit 6 = 0: formato de 24 h
    Wire.write((uint8_t)(d.diaSemana + 1));
    Wire.write(formato::binParaBcd(d.dia));
    Wire.write(formato::binParaBcd(d.mes));
    Wire.write(formato::binParaBcd((uint8_t)(d.ano - 2000)));
    if (Wire.endTransmission() != 0) return false;
    // Limpa a flag OSF
    Wire.beginTransmission(ENDERECO_RTC);
    Wire.write((uint8_t)0x0F);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom((int)ENDERECO_RTC, 1) != 1) return false;
    const uint8_t st = Wire.read();
    Wire.beginTransmission(ENDERECO_RTC);
    Wire.write((uint8_t)0x0F);
    Wire.write((uint8_t)(st & 0x7F));
    return Wire.endTransmission() == 0;
}

// Lê o RTC esperando a virada do segundo, para alinhar o relógio interno com precisão de alguns ms.
static bool sincronizarComRtc() {
    uint32_t e0, e = 0;
    bool osf = false;
    if (!rtcLer(e0, osf)) return false;
    const uint32_t t0 = millis();
    do {
        if (!rtcLer(e, osf)) return false;
        if (e != e0) break;
        delay(2);
    } while (millis() - t0 < 1300);
    definirHora(e, !osf && e >= HORA_MINIMA);
    return true;
}

static uint32_t epochLocal(uint64_t tUs) { return (uint32_t)(tUs / 1000000ULL) + (uint32_t)(int32_t)FUSO_SEG; }

// ---------- tarefa CAN ----------
static void tarefaCan(void*) {
    twai_message_t m;
    char buf[80];
    for (;;) {
        if (twai_receive(&m, pdMS_TO_TICKS(100)) != ESP_OK) continue;
        const uint64_t t = agoraUs();
        if (!m.rtr && !m.extd) {
            const uint32_t agora = millis();
            switch (m.identifier) {
                case 0x158:
                    if (m.data_length_code >= 2) {
                        sinalVel = (uint16_t)((m.data[0] << 8) | m.data[1]);
                        msVel = agora;
                    }
                    break;
                case 0x17C:
                    if (m.data_length_code >= 4) {
                        sinalRpm = (uint16_t)((m.data[2] << 8) | m.data[3]);
                        msRpm = agora;
                    }
                    break;
                case 0x188:
                    if (m.data_length_code >= 4) {
                        sinalSeletor = m.data[3];
                        msSeletor = agora;
                    }
                    break;
                case 0x324:
                    if (m.data_length_code >= 1) {
                        sinalAgua = m.data[0];
                        msAgua = agora;
                    }
                    break;
                default:
                    break;
            }
        }
        const size_t n = formato::formatarQuadro(buf, t, m.identifier, m.extd, m.rtr, m.data_length_code, m.data);
        if (xMessageBufferSend(anel, buf, n, 0) == n) {
            quadrosTotal++;
        } else {
            perdasAnel++;
        }
        ultimoQuadroMs = millis();
    }
}

// ---------- tarefa SD ----------
static bool montarSd() {
    SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
    static const uint32_t freqs[] = {20000000, 10000000, 4000000};
    for (uint32_t f : freqs) {
        if (SD.begin(PIN_SD_CS, SPI, f, "/sd", 5, false)) {
            if (SD.cardType() != CARD_NONE) {
                sdMB = (uint32_t)(SD.cardSize() / (1024ULL * 1024ULL));
                return true;
            }
            SD.end();
        }
    }
    return false;
}

static bool existe(const char* caminho) {
    struct stat st;
    return stat(caminho, &st) == 0;
}

static FILE* abrirLog(char* caminho, size_t n) {
    char nome[16];
    if (horaValida) {
        formato::Data l;
        formato::dataDeEpoch(epochLocal(agoraUs()), l);
        formato::nomeArquivo(nome, sizeof nome, l, "LOG");
        snprintf(caminho, n, "/sd/%s", nome);
    } else {
        caminho[0] = 0;
    }
    // Sem hora válida, ou nome repetido: usa numeração S0000001.LOG, S0000002.LOG...
    for (uint32_t i = 1; (caminho[0] == 0 || existe(caminho)) && i < 10000000; i++) {
        snprintf(nome, sizeof nome, "S%07u.LOG", (unsigned)i);
        snprintf(caminho, n, "/sd/%s", nome);
    }
    FILE* f = fopen(caminho, "a");
    if (f) {
        strncpy(nomeArq, caminho + 4, sizeof nomeArq - 1);
        nomeArq[sizeof nomeArq - 1] = 0;
        tamanhoArq = 0;
        quadrosArq = 0;
        Serial.printf("[SD] abriu %s\n", nomeArq);
    }
    return f;
}

static void gravarMarca(const Marca& m) {
    const char* arq = nomeArq[0] ? nomeArq : "-";
    char local[24];
    if (horaValida) {
        formato::Data d;
        formato::dataDeEpoch(epochLocal(m.tempoUs), d);
        snprintf(local, sizeof local, "%04d-%02u-%02u %02u:%02u:%02u", d.ano, d.mes, d.dia, d.hora, d.minuto, d.segundo);
    } else {
        snprintf(local, sizeof local, "sem-hora");
    }
    const bool novo = !existe("/sd/MARCAS.TXT");
    FILE* f = fopen("/sd/MARCAS.TXT", "a");
    if (!f) {
        sdErros++;
        return;
    }
    if (novo) fputs("numero;hora_local;epoch_utc;arquivo_log\n", f);
    fprintf(f, "%u;%s;%u.%06u;%s\n", (unsigned)m.numero, local, (unsigned)(m.tempoUs / 1000000ULL),
            (unsigned)(m.tempoUs % 1000000ULL), arq);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    Serial.printf("[MARCA] #%u %s %s\n", (unsigned)m.numero, local, arq);
}

static void fecharLog(FILE*& f) {
    if (!f) return;
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    f = nullptr;
    Serial.printf("[SD] fechou %s: %u quadros, %u bytes, perdas no buffer %u\n", nomeArq, (unsigned)quadrosArq,
                  (unsigned)tamanhoArq, (unsigned)perdasAnel);
    FILE* r = fopen("/sd/MARCAS.TXT", "a");
    if (r) {
        fprintf(r, "# fechado %s;quadros=%u;bytes=%u;perdas_buffer=%u;perdas_hw=%u\n", nomeArq, (unsigned)quadrosArq,
                (unsigned)tamanhoArq, (unsigned)perdasAnel, (unsigned)perdasHw);
        fclose(r);
    }
    nomeArq[0] = 0;
}

static void tarefaSd(void*) {
    static char lote[LOTE_TAM + 128];
    size_t nl = 0;
    uint32_t quadrosLote = 0;
    char msg[96];
    char caminho[32];
    FILE* f = nullptr;
    uint32_t ultimaGravacao = millis(), ultimoSync = millis(), ultimaTentativa = 0, ultimaAtividade = millis();
    uint32_t inicioJanela = millis(), contJanela = 0;
    bool sujo = false;

    for (;;) {
        // Falha de SD: tenta remontar a cada 2 s
        if (!sdOk) {
            if (millis() - ultimaTentativa >= 2000) {
                ultimaTentativa = millis();
                if (montarSd()) {
                    sdOk = true;
                    Serial.printf("[SD] montado, %u MB\n", (unsigned)sdMB);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        Marca mk;
        while (xQueueReceive(filaMarcas, &mk, 0) == pdTRUE) gravarMarca(mk);

        // Junta mensagens do buffer num lote
        size_t n = xMessageBufferReceive(anel, msg, sizeof msg, pdMS_TO_TICKS(50));
        while (n > 0) {
            contJanela++;
            if (!f && contJanela < LIMIAR_JANELA) {
                // ocioso e sem arquivo: guarda só até a janela fechar (se for tráfego de verdade, entra no arquivo)
            } else if (!f) {
                ultimaAtividade = millis();
                f = abrirLog(caminho, sizeof caminho);
                if (!f) {
                    sdErros++;
                    sdOk = false;
                    SD.end();
                    nl = 0;
                    break;
                }
            }
            memcpy(lote + nl, msg, n);
            nl += n;
            quadrosLote++;
            if (nl >= LOTE_TAM) break;
            n = xMessageBufferReceive(anel, msg, sizeof msg, 0);
        }
        if (!sdOk) continue;

        {
            const uint32_t agora = millis();
            if (agora - inicioJanela >= JANELA_MS) {
                if (contJanela >= LIMIAR_JANELA) ultimaAtividade = agora;
                contJanela = 0;
                inicioJanela = agora;
                if (!f) {  // sem arquivo e sem tráfego de verdade: descarta o que juntou
                    nl = 0;
                    quadrosLote = 0;
                }
            }
        }

        if (nl > 0 && f && (nl >= LOTE_MIN || millis() - ultimaGravacao >= LOTE_MAX_MS)) {
            const size_t g = fwrite(lote, 1, nl, f);
            if (g != nl) {
                sdErros++;
                Serial.println("[SD] ERRO de escrita, vai remontar o cartão");
                fclose(f);
                f = nullptr;
                nomeArq[0] = 0;
                SD.end();
                sdOk = false;
            } else {
                tamanhoArq += (uint32_t)nl;
                quadrosArq += quadrosLote;
                sujo = true;
            }
            nl = 0;
            quadrosLote = 0;
            ultimaGravacao = millis();
        }

        if (f && sujo && millis() - ultimoSync >= SYNC_MS) {
            fflush(f);
            fsync(fileno(f));
            ultimoSync = millis();
            sujo = false;
        }

        if (f && nl == 0 && millis() - ultimaAtividade >= SILENCIO_FECHA_MS) {
            fecharLog(f);
            sujo = false;
        }
    }
}

// ---------- tela ----------
// Código dos glifos desenhados à mão (a fonte não tem ª nem °)
static const char GLIFO_ORD = 1;  // ª
static const char GLIFO_GRAU = 2;  // °

static char ultimaLinha[8][20];

static void linhaTela(uint8_t linha, const char* texto) {
    char b[20];
    snprintf(b, sizeof b, "%-16.16s", texto);
    if (strcmp(b, ultimaLinha[linha]) == 0) return;
    strcpy(ultimaLinha[linha], b);
    oled.drawString(0, linha, b);
}

static bool temI2c(uint8_t endereco) {
    Wire.beginTransmission(endereco);
    return Wire.endTransmission() == 0;
}

// Bitmaps 8x8, uma linha por byte (bit 7 = coluna da esquerda)
static const uint8_t BMP_ORD[8] = {0x30, 0x08, 0x38, 0x48, 0x38, 0x00, 0x78, 0x00};   // ª
static const uint8_t BMP_GRAU[8] = {0x60, 0x90, 0x90, 0x60, 0x00, 0x00, 0x00, 0x00};  // °

// Converte linhas em colunas (formato de ladrilho do u8x8: byte = coluna, bit 0 = linha de cima)
static void linhasParaColunas(const uint8_t* lin, uint8_t* col) {
    for (int c = 0; c < 8; c++) {
        uint8_t v = 0;
        for (int r = 0; r < 8; r++)
            if (lin[r] & (0x80 >> c)) v |= (uint8_t)(1 << r);
        col[c] = v;
    }
}

// Escala um ladrilho 8x8 para 2x2 ladrilhos (16x16 pixels) e desenha na posição (x, y) em ladrilhos
static void desenharGlifo2x2(uint8_t x, uint8_t y, const uint8_t* bmpLinhas) {
    uint8_t col[8];
    linhasParaColunas(bmpLinhas, col);
    for (uint8_t ty = 0; ty < 2; ty++) {
        for (uint8_t tx = 0; tx < 2; tx++) {
            uint8_t tile[8];
            for (int i = 0; i < 8; i++) {
                const uint8_t c = col[tx * 4 + i / 2];  // cada coluna de origem vira duas
                uint8_t v = 0;
                for (int k = 0; k < 4; k++)  // cada linha de origem vira duas
                    if (c & (1 << (ty * 4 + k))) v |= (uint8_t)(3 << (2 * k));
                tile[i] = v;
            }
            oled.drawTile(x + tx, y + ty, 1, tile);
        }
    }
}

static char ultimaGrande[12];

// Linha 6: tamanho dobrado (8 caracteres no máximo), centralizada
static void linhaGrande(const char* texto) {
    if (strcmp(texto, ultimaGrande) == 0) return;
    strncpy(ultimaGrande, texto, sizeof ultimaGrande - 1);
    ultimaGrande[sizeof ultimaGrande - 1] = 0;
    char b[9];
    snprintf(b, sizeof b, "%-8.8s", texto);
    for (int i = 0; i < 8; i++) {
        const uint8_t x = (uint8_t)(i * 2);
        if (b[i] == GLIFO_ORD) desenharGlifo2x2(x, 6, BMP_ORD);
        else if (b[i] == GLIFO_GRAU) desenharGlifo2x2(x, 6, BMP_GRAU);
        else {
            char um[2] = {b[i], 0};
            oled.draw2x2String(x, 6, um);
        }
    }
}

static char ultimaAlta[20];

// Linha 5: letras com o dobro da altura (1x2), 16 caracteres
static void linhaAlta(const char* texto) {
    char b[20];
    snprintf(b, sizeof b, "%-16.16s", texto);
    if (strcmp(b, ultimaAlta) == 0) return;
    strcpy(ultimaAlta, b);
    oled.draw1x2String(0, 4, b);
}

static bool telaPrincipal = false;

static void atualizarTela(uint32_t fps, char marcha) {
    if (!telaPrincipal) {  // sai da tela de abertura
        oled.clear();
        memset(ultimaLinha, 0, sizeof ultimaLinha);
        ultimaAlta[0] = 0;
        ultimaGrande[0] = 0;
        telaPrincipal = true;
    }
    char b[24];
    // 1: data, hora e versão
    if (horaValida) {
        formato::Data d;
        formato::dataDeEpoch(epochLocal(agoraUs()), d);
        snprintf(b, sizeof b, "%02u/%02u %02u:%02u " VERSAO_TELA, d.dia, d.mes, d.hora, d.minuto);
    } else {
        snprintf(b, sizeof b, "%-11s " VERSAO_TELA, "SEM HORA");
    }
    linhaTela(0, b);
    // 2: CAN
    if (!canOk) snprintf(b, sizeof b, "CAN FALHOU");
    else if (fps > 0) snprintf(b, sizeof b, "CAN %u fps", (unsigned)fps);
    else snprintf(b, sizeof b, "CAN sem sinal");
    linhaTela(1, b);
    // 3: cartão e tamanho do arquivo atual
    if (sdOk) snprintf(b, sizeof b, "SD: Ok - %u MB", (unsigned)(tamanhoArq / (1024 * 1024)));
    else snprintf(b, sizeof b, "SD: ERRO");
    linhaTela(2, b);
    // 4: nome do arquivo
    if (nomeArq[0]) {
        char n[16];
        size_t i = 0;
        for (; nomeArq[i] && i < sizeof n - 1; i++) n[i] = (char)tolower((unsigned char)nomeArq[i]);
        n[i] = 0;
        linhaTela(3, n);
    } else {
        linhaTela(3, "aguardando CAN");
    }
    // 5: erros (perdas de quadros + falhas do cartão) e marcas
    const uint32_t erros = perdasAnel + perdasHw + sdErros;
    char e[8];
    if (erros > 99) snprintf(e, sizeof e, "+99");
    else snprintf(e, sizeof e, "%2u", (unsigned)erros);
    snprintf(b, sizeof b, "E:%3s Mrc:%3u", e, (unsigned)(marcas > 999 ? 999 : marcas));
    linhaAlta(b);
    // 6: marcha estimada e temperatura do líquido de arrefecimento
    const uint32_t agora = millis();
    char g[4] = {marcha ? marcha : '-', 0, 0, 0};
    int n = 1;
    if (marcha >= '1' && marcha <= '5') g[n++] = GLIFO_ORD;
    g[n] = 0;
    char t[8];
    if (agora - msAgua < SINAL_VALIDO_MS && msAgua != 0) snprintf(t, sizeof t, "%3d", (int)sinalAgua - 40);
    else snprintf(t, sizeof t, "---");
    // gera "4ª 100°" ou "P   85°"
    char L[12];
    snprintf(L, sizeof L, "%-2s %s%c", g, t, GLIFO_GRAU);
    linhaGrande(L);
}

// ---------- serial ----------
static char cmd[24];
static size_t nCmd = 0;

static void tratarComando(const char* c) {
    uint32_t e;
    if (c[0] == 'T') {
        if (formato::lerComandoT(c, &e) && rtcEscrever(e)) {
            definirHora(e, true);
            Serial.printf("OK hora UTC definida: %u\n", (unsigned)e);
        } else {
            Serial.println("ERRO: use T<epoch UTC> (ex.: T1798015632) e confira o RTC");
        }
    } else if (c[0] == '?') {
        formato::Data d;
        formato::dataDeEpoch((uint32_t)(agoraUs() / 1000000ULL), d);
        Serial.printf("v" VERSAO " hora_utc=%04d-%02u-%02u %02u:%02u:%02u valida=%d can=%d sd=%d arq=%s tam=%u quadros=%u "
                      "perdas_buf=%u perdas_hw=%u erros_sd=%u marcas=%u agua=%d seletor=%02X rpm=%u kmh=%.1f\n",
                      d.ano, d.mes, d.dia, d.hora, d.minuto, d.segundo, (int)horaValida, (int)canOk, (int)sdOk,
                      nomeArq[0] ? nomeArq : "-", (unsigned)tamanhoArq, (unsigned)quadrosTotal, (unsigned)perdasAnel,
                      (unsigned)perdasHw, (unsigned)sdErros, (unsigned)marcas, (int)sinalAgua - 40, (unsigned)sinalSeletor,
                      (unsigned)sinalRpm, sinalVel / 100.0f);
    }
}

// ---------- setup / loop ----------
static bool iniciarCan() {
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)CAN_TX, (gpio_num_t)CAN_RX, TWAI_MODE_LISTEN_ONLY);
    g.rx_queue_len = 256;
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        return false;
    }
    return true;
}

void setup() {
    pinMode(PIN_BOTAO, INPUT_PULLUP);
    Serial.begin(115200);
    delay(200);
    Serial.println("\nCRV Logger v" VERSAO " (so escuta)");

    Wire.begin(PIN_SDA, PIN_SCL);
    Wire.setClock(400000);
    const bool temOled = temI2c(0x3C) || temI2c(0x3D);
    const bool temRtc = temI2c(ENDERECO_RTC);
    Serial.printf("I2C: OLED=%d RTC=%d\n", (int)temOled, (int)temRtc);
    if (temOled) {
        if (!temI2c(0x3C)) oled.setI2CAddress(0x3D << 1);
        oled.begin();
        oled.setFont(u8x8_font_chroma48medium8_r);
        oled.clear();
    }
    memset(ultimaLinha, 0, sizeof ultimaLinha);

    bool rtcOk = temRtc && sincronizarComRtc();
    if (!rtcOk) definirHora(0, false);
    Serial.printf("RTC: %s hora_valida=%d\n", rtcOk ? "ok" : "FALHOU", (int)horaValida);

    sdOk = montarSd();
    Serial.printf("SD: %s %u MB\n", sdOk ? "ok" : "FALHOU", (unsigned)sdMB);

    canOk = iniciarCan();
    Serial.printf("CAN: %s\n", canOk ? "ok, 500 kbit/s, listen-only" : "FALHOU");

    anel = xMessageBufferCreate(TAMANHO_ANEL);
    filaMarcas = xQueueCreate(8, sizeof(Marca));
    if (!anel || !filaMarcas) {
        Serial.println("ERRO: sem memoria para o buffer");
        if (temOled) oled.drawString(0, 3, "SEM MEMORIA");
        for (;;) delay(1000);
    }
    Serial.printf("Memoria livre: %u bytes\n", (unsigned)ESP.getFreeHeap());

    if (temOled) {
        linhaTela(0, "CRV LOGGER v" VERSAO);
        linhaTela(2, temRtc ? (rtcOk ? "RTC ok" : "RTC FALHOU") : "RTC AUSENTE");
        linhaTela(3, sdOk ? "SD ok" : "SD FALHOU");
        linhaTela(4, canOk ? "CAN ok" : "CAN FALHOU");
        linhaTela(5, horaValida ? "Hora ok" : "ACERTAR A HORA");
        delay(2000);
    }

    xTaskCreatePinnedToCore(tarefaSd, "sd", 8192, nullptr, 3, nullptr, 0);
    if (canOk) xTaskCreatePinnedToCore(tarefaCan, "can", 4096, nullptr, 5, nullptr, 1);
}

void loop() {
    static uint32_t ultimaTela = 0, ultimoSeg = 0, ultimoStatus = 0, marcaMs = 0;
    static uint32_t quadrosAntes = 0, fps = 0, ultimaMarcha = 0;
    static formato::EstadoMarcha estMarcha = {0, 0, 0};
    static char marcha = 0;
    static bool raw = false, estavel = false;
    static uint32_t mudouMs = 0;
    static bool temOled = temI2c(0x3C) || temI2c(0x3D);

    while (Serial.available()) {
        const char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (nCmd) {
                cmd[nCmd] = 0;
                tratarComando(cmd);
                nCmd = 0;
            }
        } else if (nCmd < sizeof cmd - 1) {
            cmd[nCmd++] = c;
        }
    }

    // Botão: aperto curto = marca (anotada em MARCAS.TXT com a mesma hora do log)
    const bool agora = digitalRead(PIN_BOTAO) == LOW;
    if (agora != raw) {
        raw = agora;
        mudouMs = millis();
    }
    if (millis() - mudouMs >= 30 && raw != estavel) {
        estavel = raw;
        if (estavel) {
            Marca m = {++marcas, agoraUs()};
            xQueueSend(filaMarcas, &m, 0);
            marcaMs = millis() ? millis() : 1;
        }
    }

    if (millis() - ultimoSeg >= 1000) {
        ultimoSeg = millis();
        fps = quadrosTotal - quadrosAntes;
        quadrosAntes = quadrosTotal;
        if (canOk) {
            twai_status_info_t st;
            if (twai_get_status_info(&st) == ESP_OK) perdasHw = st.rx_missed_count + st.rx_overrun_count;
        }
    }
    if (millis() - ultimoStatus >= 5000) {
        ultimoStatus = millis();
        tratarComando("?");
    }
    if (millis() - ultimaMarcha >= 50) {
        ultimaMarcha = millis();
        const uint32_t agora = millis();
        const bool ok = msSeletor && msVel && msRpm && agora - msSeletor < SINAL_VALIDO_MS &&
                        agora - msVel < SINAL_VALIDO_MS && agora - msRpm < SINAL_VALIDO_MS;
        marcha = ok ? formato::marchaEstimada(estMarcha, sinalSeletor, (float)sinalRpm, sinalVel / 100.0f, agora) : 0;
        if (!ok) estMarcha.atual = estMarcha.candidata = 0;
    }
    if (temOled && millis() - ultimaTela >= 250) {
        ultimaTela = millis();
        atualizarTela(fps, marcha);
    }
    delay(5);
}
