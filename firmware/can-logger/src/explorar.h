// Exploração Honda (serviço 22, só leitura): varre identificadores de dados (DID) das ECUs do carro, descobre os que
// respondem e passa a repeti-los. Funções puras (sem Arduino), testáveis no PC.
// Só serviço 22 com DID de 2 bytes em 0x2000-0x27FF (mais F181/F112, identificação). Nada de 10, 27, 2E, 31, 14 ou 19.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace explorar {

static const uint16_t DID_INI = 0x2000;
static const uint16_t DID_FIM = 0x27FF;
static const int MAX_ECUS = 8;
static const int MAX_MONITOR = 48;

// Pedido físico: ID 18DA<ecu>F1; resposta 18DAF1<ecu>.
uint32_t idPedido(uint8_t ecu);
bool ecuPermitida(uint8_t ecu);  // 0x10-0x7F, nunca o testador (F1)
bool didPermitido(uint16_t did);  // 2000-27FF, F181, F112; F190 (VIN) é proibido

bool montarPedido(uint8_t ecu, uint16_t did, uint8_t dados[8]);  // 03 22 hi lo 00 00 00 00
void montarFluxo(uint8_t dados[8]);                               // 30 00 00 00 00 00 00 00 (controle de fluxo ISO-TP)

enum Tipo : uint8_t { NADA = 0, POSITIVA_UNICA, POSITIVA_PRIMEIRO, NEGATIVA, CONSECUTIVO };
struct Resp {
    Tipo tipo;
    uint8_t ecu;
    uint16_t did;   // positivas
    uint8_t nrc;    // negativas
    uint16_t tam;   // bytes totais da mensagem ISO-TP (positivas)
};
// Reconhece respostas do serviço 22 (62 <did>...) e negativas 7F 22 <nrc> em 18DAF1xx.
bool lerResposta(uint32_t id, bool estendido, bool remoto, uint8_t dlc, const uint8_t* dados, Resp& r);

enum Origem : uint8_t { VARREDURA = 0, MONITOR = 1, SONDA = 2 };
struct Pedido {
    uint8_t ecu;
    uint16_t did;
    Origem origem;
};

class Exploracao {
public:
    Exploracao();
    // Escolhe o próximo pedido. agoraMs serve para repetir as sondas de presença a cada SONDA_MS.
    bool proximo(uint32_t agoraMs, Pedido& p);
    bool adicionarEcu(uint8_t ecu);                          // ECU que respondeu: entra na varredura
    bool adicionarMonitor(uint8_t ecu, uint16_t did, uint16_t tam);  // DID que respondeu: passa a ser repetido
    int numEcus() const { return nEcus_; }
    uint8_t ecu(int i) const { return ecus_[i]; }
    int numMonitor() const { return nMon_; }
    uint8_t monEcu(int i) const { return mon_[i].ecu; }
    uint16_t monDid(int i) const { return mon_[i].did; }
    uint16_t monTam(int i) const { return mon_[i].tam; }
    uint32_t& monPedidos(int i) { return mon_[i].pedidos; }
    uint32_t& monRespostas(int i) { return mon_[i].respostas; }
    int percentual() const;     // 0-100 da varredura (média das ECUs)
    bool varreduraCompleta() const { return percentual() >= 100; }
    static const uint32_t SONDA_MS = 180000;

private:
    struct Mon {
        uint8_t ecu;
        uint16_t did;
        uint16_t tam;
        uint32_t pedidos, respostas;
    };
    uint8_t ecus_[MAX_ECUS];
    uint16_t cur_[MAX_ECUS];  // próximo DID (deslocamento) da varredura de cada ECU
    int nEcus_;
    Mon mon_[MAX_MONITOR];
    int nMon_;
    int monPos_, ecuPos_;
    uint32_t cont_;
    int sondaPos_;
    uint32_t sondaIni_;
    bool sondando_;
};

}  // namespace explorar
