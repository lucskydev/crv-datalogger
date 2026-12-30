// Logger CAN autônomo para o CR-V: ESP32 + SN65HVD230 + microSD + RTC DS3231 + OLED + botão.
// Escuta o barramento e grava em texto no formato do `candump -L`, uma linha por quadro, com hora UTC do RTC.
// Desde a 0.3 também faz consultas OBD-II padrão (serviço 01, lista fixa de PIDs, 10 pedidos/s) enquanto o carro está
// com o barramento ativo. Um jumper de GPIO27 para GND desliga a transmissão (volta a só escutar), e o firmware volta
// sozinho a só escutar se os contadores de erro do CAN subirem. Os pedidos também ficam no .LOG (ID 18DB33F1).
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
#include <stdarg.h>
#include "explorar.h"
#include "obd.h"

#define VERSAO "0.5.2"
#define VERSAO_TELA "v0.5"

#ifndef CAN_TX
#define CAN_TX 25
#endif
#ifndef CAN_RX
#define CAN_RX 26
#endif
#ifndef HONDA_EXPLORAR
#define HONDA_EXPLORAR 1  // 0 = sem a exploração Honda (serviço 22); as consultas OBD padrão continuam
#endif
#ifndef HONDA_VARREDURA
#define HONDA_VARREDURA 0  // 1 = refaz a varredura de DIDs (0.4); 0 = só lê os 49 DIDs já conhecidos (0.5)
#endif
#ifndef HONDA_INTERVALO_MS
#define HONDA_INTERVALO_MS 50  // intervalo entre pedidos Honda (20/s). Serial: R<ms> muda entre 30 e 300
#endif
#ifndef OBD_CONSULTAS
#define OBD_CONSULTAS 1  // 0 = firmware que nunca transmite (só escuta)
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
static const int PIN_SO_ESCUTA = 27;  // jumper para GND = não transmitir (INPUT_PULLUP; sem jumper = consultas ligadas)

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

// Consultas OBD
enum ObdEstado : uint8_t { OBD_DESLIGADO = 0, OBD_ESPERA = 1, OBD_CONSULTANDO = 2, OBD_RECUOU = 3 };
static volatile uint8_t obdEstado = OBD_DESLIGADO;
static volatile bool obdDesligarPedido = false;  // comando serial O0
static volatile uint32_t obdEnviados = 0, obdRespostas = 0, obdTimeouts = 0, obdFalhasTx = 0;
static volatile uint32_t obdRespEcu11 = 0, obdRespEcu1D = 0;
static volatile uint32_t perdasHwBase = 0;

// Exploração Honda (serviço 22, só leitura): varredura de DIDs + repetição dos que respondem
static explorar::Exploracao explor;
static volatile bool hdDesligarPedido = false;  // comando serial H0
static volatile uint32_t hdIntervaloMs = HONDA_INTERVALO_MS;
// Câmbio (bloco 1D:2201): marcha real, rotações de entrada e saída, ATF
static volatile uint8_t cbMarcha = 0;
static volatile uint16_t cbEntrada = 0, cbSaida = 0, cbMotor = 0;
static volatile int cbAtf = 0;
static volatile uint32_t msCambio = 0, cbBlocos = 0;
static volatile int cbDesvio = 0, cbPico = 0;
static volatile bool cbDesvioOk = false;
static volatile uint32_t cbEventos = 0;
static volatile uint32_t hdEnviados = 0, hdPositivas = 0, hdNegativas = 0, hdSemResp = 0, hdFalhasTx = 0;
static char obdMotivo[48] = "";
static float obdValor[256];
static uint32_t obdMs[256];
static uint16_t obdPedidos[256], obdRecebidos[256];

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

// ---------- CAN (controlador TWAI) ----------
// transmitir = true: modo normal (confirma quadros e pode enviar pedidos). false: só escuta, nunca transmite.
static bool iniciarCan(bool transmitir) {
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)CAN_TX, (gpio_num_t)CAN_RX,
                                                          transmitir ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
    g.rx_queue_len = 256;
    g.tx_queue_len = 4;
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        return false;
    }
    return true;
}

// ---------- tarefa CAN ----------
// Volta ao modo só escuta (reinstala o controlador sem transmissão). Só a tarefa CAN chama isto.
static void obdRecuar(const char* motivo, ObdEstado novo) {
    twai_status_info_t st;
    if (twai_get_status_info(&st) == ESP_OK) perdasHwBase += st.rx_missed_count + st.rx_overrun_count;
    twai_stop();
    twai_driver_uninstall();
    strncpy(obdMotivo, motivo, sizeof obdMotivo - 1);
    obdMotivo[sizeof obdMotivo - 1] = 0;
    obdEstado = novo;
    if (!iniciarCan(false)) {
        canOk = false;
        Serial.println("ERRO: nao foi possivel reiniciar o CAN em modo so escuta");
        return;
    }
    Serial.printf("OBD: consultas desligadas (%s); so escuta\n", motivo);
}

// Guarda uma linha candump -L no anel (usado para os pedidos que o próprio logger envia)
static void registrarQuadro(uint64_t t, const twai_message_t& m) {
    char buf[80];
    const size_t n = formato::formatarQuadro(buf, t, m.identifier, m.extd, m.rtr, m.data_length_code, m.data);
    if (xMessageBufferSend(anel, buf, n, 0) == n) quadrosTotal++;
    else perdasAnel++;
}

static void tarefaCan(void*) {
    twai_message_t m;
    char buf[80];
    obd::Agenda agenda;
    // Barramento "acordado": pelo menos LIMIAR_JANELA quadros em JANELA_MS (a mesma regra que abre o arquivo)
    uint32_t janelaIni = millis(), janelaN = 0, ultimaAtiva = 0, ativoDesde = 0;
    bool ativo = false;
    uint32_t proxTx = 0, ultimaSaude = millis(), janelaSaudeIni = millis(), falhasBase = 0, falhasFila = 0;
    uint8_t pidPendente = 0;
    bool pendenteRespondido = true;
    uint32_t ultObdMs = 0, ultHdMs = 0;  // evita pedidos OBD e Honda quase ao mesmo tempo (a ECU ignora o segundo)
    explorar::Pedido hdPend = {0, 0, explorar::VARREDURA};
    bool hdPendAtivo = false;
    uint32_t hdPendMs = 0, hdProx = 0, hdSegura = 0;
    explorar::Remontagem rem;
    uint8_t remEcu = 0;
    explorar::Patinacao patina;
    // Decodifica o bloco 1D:2201 (índices a partir do 1º byte depois do DID; ver doc crv-blocos-honda-decodificados)
    auto processarCambio = [&](const uint8_t* p, int len, uint32_t agoraMs) {
        if (len < 29) return;
        cbMotor = (uint16_t)((p[7] << 8) | p[8]);
        cbSaida = (uint16_t)((p[9] << 8) | p[10]);
        cbEntrada = (uint16_t)((p[11] << 8) | p[12]);
        cbAtf = (int)p[26] - 40;
        cbMarcha = p[28];
        msCambio = agoraMs;
        cbBlocos++;
        const uint8_t g = (cbMarcha >= 1 && cbMarcha <= 5) ? cbMarcha : 0;
        const explorar::Patinacao::Evento ev = patina.atualizar(agoraMs, g, cbEntrada, cbSaida);
        cbDesvioOk = patina.valido();
        cbDesvio = patina.desvioDecimos();
        cbPico = patina.picoDecimos();
        cbEventos = patina.eventos();
        if (ev != explorar::Patinacao::NENHUM) {
            // quadro sintético no .LOG (ID 7F0): tipo 1 início / 2 fim, marcha, desvio e pico (0,1%, int16), entrada rpm
            twai_message_t e;
            memset(&e, 0, sizeof e);
            e.identifier = 0x7F0;
            e.data_length_code = 8;
            e.data[0] = (uint8_t)ev;
            e.data[1] = g;
            e.data[2] = (uint8_t)((cbDesvio >> 8) & 0xFF);
            e.data[3] = (uint8_t)(cbDesvio & 0xFF);
            e.data[4] = (uint8_t)((cbPico >> 8) & 0xFF);
            e.data[5] = (uint8_t)(cbPico & 0xFF);
            e.data[6] = (uint8_t)(cbEntrada >> 8);
            e.data[7] = (uint8_t)(cbEntrada & 0xFF);
            registrarQuadro(agoraUs(), e);
        }
    };
    for (;;) {
        const bool recebeu = twai_receive(&m, pdMS_TO_TICKS(5)) == ESP_OK;
        const uint32_t agora = millis();
        if (recebeu) {
            const uint64_t t = agoraUs();
            if (!m.rtr && !m.extd) {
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
            obd::Resposta r;
            if (obd::lerResposta(m.identifier, m.extd, m.rtr, m.data_length_code, m.data, r)) {
                float v;
                const char* u;
                if (obd::decodificar(r, v, u)) {
                    obdValor[r.pid] = v;
                    obdMs[r.pid] = agora;
                }
                obdRespostas++;
                if (obdRecebidos[r.pid] < 65535) obdRecebidos[r.pid]++;
                if (r.ecu == 0x11) obdRespEcu11++;
                else obdRespEcu1D++;
                if (r.pid == pidPendente) pendenteRespondido = true;
            }
#if HONDA_EXPLORAR
            explorar::Resp hr;
            if (explorar::lerResposta(m.identifier, m.extd, m.rtr, m.data_length_code, m.data, hr)) {
                if (hr.tipo == explorar::CONSECUTIVO) {
                    if (rem.ativa() && hr.ecu == remEcu && rem.consecutivo(m.data)) processarCambio(rem.dados(), rem.tamanho(), agora);
                } else if (hdPendAtivo && hr.ecu == hdPend.ecu) {
                    if ((hr.tipo == explorar::POSITIVA_UNICA || hr.tipo == explorar::POSITIVA_PRIMEIRO) && hr.did == hdPend.did) {
                        hdPositivas++;
                        explor.adicionarEcu(hr.ecu);
                        explor.adicionarMonitor(hr.ecu, hr.did, hr.tam);
                        for (int i = 0; i < explor.numMonitor(); i++)
                            if (explor.monEcu(i) == hr.ecu && explor.monDid(i) == hr.did) explor.monRespostas(i)++;
                        if (hr.tipo == explorar::POSITIVA_PRIMEIRO) {
                            if (hr.ecu == 0x1D && hr.did == 0x2201) {
                                rem.primeiro(m.data, hr.tam);
                                remEcu = hr.ecu;
                            }
                            // resposta em vários quadros: manda o controle de fluxo (continue, sem limite, sem pausa)
                            twai_message_t fc;
                            memset(&fc, 0, sizeof fc);
                            fc.extd = 1;
                            fc.identifier = explorar::idPedido(hr.ecu);
                            fc.data_length_code = 8;
                            explorar::montarFluxo(fc.data);
                            if (twai_transmit(&fc, 0) == ESP_OK) registrarQuadro(agoraUs(), fc);
                            else hdFalhasTx++;
                            hdSegura = agora + 30;  // deixa os quadros seguintes chegarem antes do próximo pedido
                        }
                        hdPendAtivo = false;
                    } else if (hr.tipo == explorar::NEGATIVA) {
                        hdNegativas++;
                        explor.adicionarEcu(hr.ecu);  // quem responde (mesmo negando) existe
                        hdPendAtivo = false;
                    }
                }
            }
#endif
            const size_t n = formato::formatarQuadro(buf, t, m.identifier, m.extd, m.rtr, m.data_length_code, m.data);
            if (xMessageBufferSend(anel, buf, n, 0) == n) {
                quadrosTotal++;
            } else {
                perdasAnel++;
            }
            ultimoQuadroMs = agora;
            janelaN++;
        }

        // atividade do barramento
        if (agora - janelaIni >= JANELA_MS) {
            if (janelaN >= LIMIAR_JANELA) {
                if (!ativo) ativoDesde = agora;
                ativo = true;
                ultimaAtiva = agora;
            }
            janelaIni = agora;
            janelaN = 0;
        }
        if (ativo && agora - ultimaAtiva >= 1000) ativo = false;

#if OBD_CONSULTAS
        if (obdEstado == OBD_ESPERA || obdEstado == OBD_CONSULTANDO) {
            if (obdDesligarPedido) {
                obdRecuar("comando serial", OBD_DESLIGADO);
                continue;
            }
            if (digitalRead(PIN_SO_ESCUTA) == LOW) {
                obdRecuar("jumper", OBD_DESLIGADO);
                continue;
            }
            // Saúde do controlador, 1 vez por segundo; falhas contadas em janelas de 10 s
            if (agora - ultimaSaude >= 100) {
                ultimaSaude = agora;
                twai_status_info_t st;
                if (twai_get_status_info(&st) == ESP_OK) {
                    if (agora - janelaSaudeIni >= 10000) {
                        janelaSaudeIni = agora;
                        falhasBase = st.tx_failed_count;
                        falhasFila = 0;
                    }
                    const bool caido = st.state == TWAI_STATE_BUS_OFF || st.state == TWAI_STATE_RECOVERING;
                    if (obd::devoRecuar(st.tx_error_counter, st.rx_error_counter, caido,
                                        (st.tx_failed_count - falhasBase) + falhasFila)) {
                        char mot[48];
                        snprintf(mot, sizeof mot, "tx%u rx%u fal%u arb%u bus%u est%d", (unsigned)st.tx_error_counter,
                                 (unsigned)st.rx_error_counter, (unsigned)(st.tx_failed_count - falhasBase) + (unsigned)falhasFila,
                                 (unsigned)st.arb_lost_count, (unsigned)st.bus_error_count, (int)st.state);
                        obdRecuar(mot, OBD_RECUOU);
                        continue;
                    }
                }
            }
            // Só consulta com o barramento ativo há 3 s e o motor desligado (rpm 0, só ignição) ou já ligado (>= 500 rpm);
            // durante a partida (rpm entre 1 e 499) espera.
            const bool rpmOk = msRpm != 0 && agora - msRpm < SINAL_VALIDO_MS && (sinalRpm == 0 || sinalRpm >= 500);
            const bool pode = ativo && agora - ativoDesde >= 3000 && rpmOk;
            obdEstado = pode ? OBD_CONSULTANDO : OBD_ESPERA;
            if (pode && (int32_t)(agora - proxTx) >= 0
#if HONDA_EXPLORAR
                && !hdPendAtivo && (int32_t)(agora - hdSegura) >= 0 && agora - ultHdMs >= 20
#endif
            ) {
                proxTx = agora + 100;  // 10 pedidos por segundo
                ultObdMs = agora;
                if (!pendenteRespondido) obdTimeouts++;
                const uint8_t pid = agenda.proximo();
                twai_message_t q;
                memset(&q, 0, sizeof q);
                q.extd = 1;
                // Retransmissão automática ligada: perder a arbitragem (o 18DB33F1 é o ID de menor prioridade do barramento)
                // é normal e o controlador repete sozinho. Erros de verdade sobem o contador TEC e o recuo desliga tudo.
                q.identifier = obd::ID_PEDIDO;
                q.data_length_code = 8;
                if (obd::montarPedido(pid, q.data)) {
                    if (twai_transmit(&q, 0) == ESP_OK) {
                        obdEnviados++;
                        if (obdPedidos[pid] < 65535) obdPedidos[pid]++;
                        pidPendente = pid;
                        pendenteRespondido = false;
                        registrarQuadro(agoraUs(), q);
                    } else {
                        obdFalhasTx++;
                        falhasFila++;
                    }
                }
            }
#if HONDA_EXPLORAR
            if (hdPendAtivo && agora - hdPendMs >= 150) {
                if (hdPend.origem != explorar::SONDA) hdSemResp++;
                hdPendAtivo = false;
            }
            if (pode && !hdDesligarPedido && !hdPendAtivo && (int32_t)(agora - hdProx) >= 0 && (int32_t)(agora - hdSegura) >= 0 &&
                agora - ultObdMs >= 20) {
                hdProx = agora + hdIntervaloMs;  // intervalo configurável (padrão 50 ms)
                ultHdMs = agora;
                explorar::Pedido pd;
                twai_message_t q;
                memset(&q, 0, sizeof q);
                q.extd = 1;
                q.data_length_code = 8;
                if (explor.proximo(agora, pd) && explorar::montarPedido(pd.ecu, pd.did, q.data)) {
                    q.identifier = explorar::idPedido(pd.ecu);
                    if (twai_transmit(&q, 0) == ESP_OK) {
                        hdEnviados++;
                        hdPend = pd;
                        hdPendAtivo = true;
                        hdPendMs = agora;
                        registrarQuadro(agoraUs(), q);
                    } else {
                        hdFalhasTx++;
                        falhasFila++;
                    }
                }
            }
#endif
        }
#endif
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
// Layout (OLED 128x64 = 16 colunas x 8 linhas de ladrilhos de 8 px):
//   linhas 0-2  letras grandes (16x24 px): marcha, temperatura da água, grau e número da marca
//   linha 3     data, hora com segundos
//   linha 4     CAN
//   linha 5     cartão e tamanho do arquivo atual
//   linha 6     nome do arquivo
//   linha 7     erros e versão
static char ultimaLinha[8][20];
static char ultimoTopo[24];

static void linhaTela(uint8_t linha, const char* texto) {
    char b[20];
    snprintf(b, sizeof b, "%-16.16s", texto);
    if (strcmp(b, ultimaLinha[linha]) == 0) return;
    strcpy(ultimaLinha[linha], b);
    oled.setFont(u8x8_font_chroma48medium8_r);
    oled.drawString(0, linha, b);
}

static bool temI2c(uint8_t endereco) {
    Wire.beginTransmission(endereco);
    return Wire.endTransmission() == 0;
}

// Linhas 0 e 1: "D 101/ 85  35" (marcha, água, ATF, marca) com letras de 8x16 px.
static void linhaTopo(char marcha, bool aguaOk, int agua, bool atfOk, int atf, unsigned marcas) {
    char b[24];
    char t[6], a[6];
    if (aguaOk) snprintf(t, sizeof t, "%3d", agua);
    else snprintf(t, sizeof t, "---");
    if (atfOk) snprintf(a, sizeof a, "%3d", atf);
    else snprintf(a, sizeof a, "---");
    snprintf(b, sizeof b, "%c %s/%s  %2u", marcha ? marcha : '-', t, a, marcas > 99 ? 99u : marcas);
    if (strcmp(b, ultimoTopo) == 0) return;
    strcpy(ultimoTopo, b);
    char l[20];
    snprintf(l, sizeof l, "%-16.16s", b);
    oled.setFont(u8x8_font_8x13B_1x2_r);
    oled.drawString(0, 0, l);
}

static bool telaPrincipal = false;

static void atualizarTela(uint32_t fps, char marcha) {
    if (!telaPrincipal) {  // sai da tela de abertura
        oled.clear();
        memset(ultimaLinha, 0, sizeof ultimaLinha);
        ultimoTopo[0] = 0;
        telaPrincipal = true;
    }
    char b[24];
    // 0-1: marcha, temperatura da água, temperatura do ATF e número da marca
    const uint32_t agora = millis();
    const bool aguaOk = (msAgua != 0 && agora - msAgua < SINAL_VALIDO_MS);
    const bool atfOk = (msCambio != 0 && agora - msCambio < 3000 && cbAtf > -30 && cbAtf < 160);
    linhaTopo(marcha, aguaOk, (int)sinalAgua - 40, atfOk, (int)cbAtf, (unsigned)marcas);
    // 3: data e hora com segundos
    if (horaValida) {
        formato::Data d;
        formato::dataDeEpoch(epochLocal(agoraUs()), d);
        snprintf(b, sizeof b, "%02u/%02u %02u:%02u:%02u", d.dia, d.mes, d.hora, d.minuto, d.segundo);
    } else {
        snprintf(b, sizeof b, "SEM HORA");
    }
    linhaTela(3, b);
    // 4: CAN
    if (!canOk) snprintf(b, sizeof b, "CAN FALHOU");
    else if (fps > 0) {
#if HONDA_EXPLORAR
        const bool hdAtivo = obdEstado == OBD_CONSULTANDO && !hdDesligarPedido;
        const int pct = explor.percentual();
        if (hdAtivo && pct >= 100) snprintf(b, sizeof b, "CAN %u fps H**", (unsigned)fps);
        else if (hdAtivo) snprintf(b, sizeof b, "CAN %u fps H%02d", (unsigned)fps, pct);
        else
#endif
            snprintf(b, sizeof b, "CAN %u fps", (unsigned)fps);
    }
    else snprintf(b, sizeof b, "CAN sem sinal");
    linhaTela(4, b);
    // 5: cartão e tamanho do arquivo atual
    if (sdOk) snprintf(b, sizeof b, "SD: Ok - %u MB", (unsigned)(tamanhoArq / (1024 * 1024)));
    else snprintf(b, sizeof b, "SD: ERRO");
    linhaTela(5, b);
    // 6: nome do arquivo
    if (nomeArq[0]) {
        char n[16];
        size_t i = 0;
        for (; nomeArq[i] && i < sizeof n - 1; i++) n[i] = (char)tolower((unsigned char)nomeArq[i]);
        n[i] = 0;
        linhaTela(6, n);
    } else {
        linhaTela(6, "aguardando CAN");
    }
    // 7: erros (perdas de quadros + falhas do cartão) e versão
    const uint32_t erros = perdasAnel + perdasHw + sdErros;
    char e[8];
    if (erros > 99) snprintf(e, sizeof e, "+99");
    else snprintf(e, sizeof e, "%u", (unsigned)erros);
    char esq[12];
    snprintf(esq, sizeof esq, "E:%s", e);
    static const char ESTADO_OBD[4] = {'0', '-', '1', 'X'};  // desligado, em espera, consultando, recuou por erro
    snprintf(b, sizeof b, "%-5s OBD:%c %s", esq, ESTADO_OBD[obdEstado & 3], VERSAO_TELA);
    linhaTela(7, b);
}

// ---------- serial ----------
static char cmd[24];
static size_t nCmd = 0;

// Saída do bloco de estado: vai para a serial e, a cada 30 s, também para /sd/ESTADO.TXT (para analisar sem o notebook)
static char estBuf[6144];
static size_t estN = 0;
static bool estCapturando = false;
static void emitir(const char* fmt, ...) {
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    Serial.write((const uint8_t*)tmp, (size_t)(n < (int)sizeof tmp ? n : sizeof tmp - 1));
    if (estCapturando) {
        const size_t k = (size_t)(n < (int)sizeof tmp ? n : sizeof tmp - 1);
        if (estN + k < sizeof estBuf) {
            memcpy(estBuf + estN, tmp, k);
            estN += k;
        }
    }
}

static void gravarEstadoSd() {
    if (!sdOk || estN == 0) return;
    char local[24];
    if (horaValida) {
        formato::Data d;
        formato::dataDeEpoch(epochLocal(agoraUs()), d);
        snprintf(local, sizeof local, "%04d-%02u-%02u %02u:%02u:%02u", d.ano, d.mes, d.dia, d.hora, d.minuto, d.segundo);
    } else {
        snprintf(local, sizeof local, "sem-hora");
    }
    FILE* f = fopen("/sd/ESTADO.TXT", "a");
    if (!f) {
        sdErros++;
        return;
    }
    fprintf(f, "# %s hora_local arq=%s\n", local, nomeArq[0] ? nomeArq : "-");
    fwrite(estBuf, 1, estN, f);
    fclose(f);
}

static void tratarComando(const char* c) {
    uint32_t e;
    if (c[0] == 'T') {
        if (formato::lerComandoT(c, &e) && rtcEscrever(e)) {
            definirHora(e, true);
            Serial.printf("OK hora UTC definida: %u\n", (unsigned)e);
        } else {
            Serial.println("ERRO: use T<epoch UTC> (ex.: T1798015632) e confira o RTC");
        }
    } else if (c[0] == 'O' && c[1] == '0') {
        obdDesligarPedido = true;
        Serial.println("OK: consultas OBD serao desligadas (so escuta ate reiniciar)");
    } else if (c[0] == 'R' && c[1] >= '0' && c[1] <= '9') {
        int ms = atoi(c + 1);
        if (ms < 30) ms = 30;
        if (ms > 300) ms = 300;
        hdIntervaloMs = (uint32_t)ms;
        Serial.printf("OK: intervalo entre pedidos Honda = %d ms\n", ms);
    } else if (c[0] == 'H' && c[1] == '0') {
        hdDesligarPedido = true;
        Serial.println("OK: exploracao Honda (servico 22) desligada; consultas OBD padrao continuam");
    } else if (c[0] == '?') {
        formato::Data d;
        formato::dataDeEpoch((uint32_t)(agoraUs() / 1000000ULL), d);
        emitir("v" VERSAO " hora_utc=%04d-%02u-%02u %02u:%02u:%02u valida=%d can=%d sd=%d arq=%s tam=%u quadros=%u "
                      "perdas_buf=%u perdas_hw=%u erros_sd=%u marcas=%u agua=%d seletor=%02X rpm=%u kmh=%.1f\n",
                      d.ano, d.mes, d.dia, d.hora, d.minuto, d.segundo, (int)horaValida, (int)canOk, (int)sdOk,
                      nomeArq[0] ? nomeArq : "-", (unsigned)tamanhoArq, (unsigned)quadrosTotal, (unsigned)perdasAnel,
                      (unsigned)perdasHw, (unsigned)sdErros, (unsigned)marcas, (int)sinalAgua - 40, (unsigned)sinalSeletor,
                      (unsigned)sinalRpm, sinalVel / 100.0f);
        twai_status_info_t cst;
        if (twai_get_status_info(&cst) == ESP_OK)
            emitir("CAN estado=%d tx_err=%u rx_err=%u falhas_tx=%u arb_perdidas=%u erros_bus=%u fila_tx=%u\n", (int)cst.state,
                          (unsigned)cst.tx_error_counter, (unsigned)cst.rx_error_counter, (unsigned)cst.tx_failed_count,
                          (unsigned)cst.arb_lost_count, (unsigned)cst.bus_error_count, (unsigned)cst.msgs_to_tx);
        emitir("OBD estado=%u env=%u resp=%u (motor %u, 1D %u) sem_resp=%u falhas_tx=%u%s%s\n", (unsigned)obdEstado,
                      (unsigned)obdEnviados, (unsigned)obdRespostas, (unsigned)obdRespEcu11, (unsigned)obdRespEcu1D,
                      (unsigned)obdTimeouts, (unsigned)obdFalhasTx, obdMotivo[0] ? " motivo=" : "", obdMotivo);
#if HONDA_EXPLORAR
        emitir("HONDA %s varredura=%d%% ecus=%d env=%u positivas=%u negativas=%u sem_resp=%u falhas_tx=%u monitor=%d\n",
                      hdDesligarPedido ? "desligada" : "ligada", explor.percentual(), explor.numEcus(), (unsigned)hdEnviados,
                      (unsigned)hdPositivas, (unsigned)hdNegativas, (unsigned)hdSemResp, (unsigned)hdFalhasTx, explor.numMonitor());
        emitir("CAMBIO marcha=%u entrada=%u saida=%u motor=%u atf=%d desvio=%s%d.%d%% pico=%d.%d%% eventos=%u blocos=%u intervalo=%ums\n",
                      (unsigned)cbMarcha, (unsigned)cbEntrada, (unsigned)cbSaida, (unsigned)cbMotor, (int)cbAtf, cbDesvioOk ? "" : "(inv)",
                      (int)cbDesvio / 10, (int)abs((int)cbDesvio % 10), (int)cbPico / 10, (int)abs((int)cbPico % 10), (unsigned)cbEventos,
                      (unsigned)cbBlocos, (unsigned)hdIntervaloMs);
        for (int i = 0; i < explor.numEcus(); i++) emitir("  ECU %02X responde\n", explor.ecu(i));
        static uint8_t cicloLista = 0;
        if (explor.emVarredura() || (cicloLista++ % 6) == 0)  // no modo monitor a lista sai a cada 30 s
        for (int i = 0; i < explor.numMonitor(); i++)
            emitir("  DID %02X:%04X tam=%u pedidos=%u respostas=%u\n", explor.monEcu(i), explor.monDid(i),
                          (unsigned)explor.monTam(i), (unsigned)explor.monPedidos(i), (unsigned)explor.monRespostas(i));
#endif
        static const uint8_t PIDS[] = {0x05, 0x04, 0x11, 0x49, 0x4A, 0x0B, 0x10, 0x06, 0x34, 0x0E, 0x0F, 0x42, 0x33, 0x3C, 0x1F, 0x0C, 0x0D};
        for (uint8_t pid : PIDS) {
            if (!obdPedidos[pid]) continue;
            emitir("  PID %02X: pedidos=%u respostas=%u", pid, (unsigned)obdPedidos[pid], (unsigned)obdRecebidos[pid]);
            if (obdMs[pid]) emitir(" ultimo=%.2f (ha %u ms)", obdValor[pid], (unsigned)(millis() - obdMs[pid]));
            emitir("\n");
        }
    }
}

// ---------- setup / loop ----------
void setup() {
    pinMode(PIN_BOTAO, INPUT_PULLUP);
    pinMode(PIN_SO_ESCUTA, INPUT_PULLUP);
    Serial.begin(115200);
    delay(200);
    Serial.println("\nCRV Logger v" VERSAO " (escuta + consultas OBD padrao + leitura Honda do cambio)");
#if HONDA_EXPLORAR && !HONDA_VARREDURA
    explor.modoMonitor();
#endif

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

    delay(5);  // deixa o nível do pino do jumper estabilizar
    const bool transmitir = OBD_CONSULTAS && digitalRead(PIN_SO_ESCUTA) == HIGH;
    canOk = iniciarCan(transmitir);
    obdEstado = (transmitir && canOk) ? OBD_ESPERA : OBD_DESLIGADO;
    if (!transmitir) strncpy(obdMotivo, OBD_CONSULTAS ? "jumper" : "compilado sem consultas", sizeof obdMotivo - 1);
    Serial.printf("CAN: %s\n", !canOk ? "FALHOU" : transmitir ? "ok, 500 kbit/s, consultas OBD ligadas" : "ok, 500 kbit/s, so escuta");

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
    if (canOk) xTaskCreatePinnedToCore(tarefaCan, "can", 6144, nullptr, 5, nullptr, 1);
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
            if (twai_get_status_info(&st) == ESP_OK) perdasHw = perdasHwBase + st.rx_missed_count + st.rx_overrun_count;
        }
    }
    if (millis() - ultimoStatus >= 5000) {
        ultimoStatus = millis();
        static uint32_t ultimoEstadoSd = 0;
        estCapturando = sdOk && millis() - ultimoEstadoSd >= 30000;
        estN = 0;
        tratarComando("?");
        if (estCapturando) {
            gravarEstadoSd();
            ultimoEstadoSd = millis();
            estCapturando = false;
        }
    }
    if (millis() - ultimaMarcha >= 50) {
        ultimaMarcha = millis();
        const uint32_t agora = millis();
        const bool ok = msSeletor && msVel && msRpm && agora - msSeletor < SINAL_VALIDO_MS &&
                        agora - msVel < SINAL_VALIDO_MS && agora - msRpm < SINAL_VALIDO_MS;
        marcha = ok ? formato::marchaEstimada(estMarcha, sinalSeletor, (float)sinalRpm, sinalVel / 100.0f, agora) : 0;
        if (!ok) estMarcha.atual = estMarcha.candidata = 0;
        // marcha real do câmbio (leitura Honda), quando recente e em D
        if (msCambio != 0 && agora - msCambio < 2000 && cbMarcha >= 1 && cbMarcha <= 5) marcha = (char)('0' + cbMarcha);
    }
    if (temOled && millis() - ultimaTela >= 250) {
        ultimaTela = millis();
        atualizarTela(fps, marcha);
    }
    delay(5);
}
