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
static const int MAX_MONITOR = 64;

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
    // Modo monitor (0.5): sem varredura nem sondas; lê os 49 DIDs já descobertos, 4 deles em ritmo rápido
    void modoMonitor();
    bool emVarredura() const { return varredura_; }
    int percentual() const;     // 0-100 da varredura (média das ECUs); 100 no modo monitor
    bool varreduraCompleta() const { return percentual() >= 100; }
    static const uint32_t SONDA_MS = 180000;

private:
    struct Mon {
        uint8_t ecu;
        uint16_t did;
        uint16_t tam;
        uint32_t pedidos, respostas;
        bool rapido;
    };
    int proxIndice(bool rapido, int& pos);
    bool proximoMonitor(Pedido& p);
    bool varredura_;
    int posRapido_, posLento_;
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

// Remonta uma resposta ISO-TP de serviço 22 (62 <did> dados...). O primeiro quadro traz 3 bytes de dados, cada consecutivo 7.
class Remontagem {
public:
    static const int MAX = 64;
    Remontagem() { limpar(); }
    void limpar() { n_ = total_ = 0; prox_ = 1; ativa_ = false; }
    bool ativa() const { return ativa_; }
    // Primeiro quadro (10 LL 62 hi lo d0 d1 d2): tam = LL (inclui 62 e o DID)
    void primeiro(const uint8_t dados[8], uint16_t tam);
    // Quadro consecutivo (2N ...). true quando a mensagem ficou completa. Sequência errada cancela.
    bool consecutivo(const uint8_t dados[8]);
    int tamanho() const { return n_; }
    const uint8_t* dados() const { return buf_; }

private:
    uint8_t buf_[MAX];
    int n_, total_;
    uint8_t prox_;
    bool ativa_;
};

// Diagnóstico de patinação das embreagens: compara rotação de entrada / saída com a relação de cada marcha.
class Patinacao {
public:
    enum Evento : uint8_t { NENHUM = 0, INICIO = 1, FIM = 2 };
    Patinacao() { reiniciar(); }
    // marcha real do câmbio (1-5), rotações de entrada e saída em rpm. Devolve INICIO/FIM quando muda o estado do evento.
    Evento atualizar(uint32_t ms, uint8_t marcha, uint16_t entrada, uint16_t saida);
    int desvioDecimos() const { return desvio_; }   // 0,1% (negativo = entrada abaixo do esperado); 0 se inválido
    bool valido() const { return valido_; }
    int picoDecimos() const { return pico_; }       // maior |desvio| do evento em curso ou do último
    bool emEvento() const { return evento_; }
    uint32_t eventos() const { return eventos_; }
    static int relacaoMil(uint8_t marcha);          // 2786 1684 1128 773 592; 0 fora de 1-5
    static const int LIMITE_DECIMOS = 30;           // 3,0%
    static const int SAIDA_DECIMOS = 20;            // volta para 2,0%
    static const uint32_t MIN_MS = 500;             // acima do limite por pelo menos 500 ms
    static const uint32_t ESTAVEL_MS = 1000;        // ignora o primeiro 1 s depois de trocar de marcha

private:
    void reiniciar();
    uint8_t marchaAnt_;
    uint32_t desdeMarcha_, acima_;
    int desvio_, pico_;
    bool valido_, evento_, contando_;
    uint32_t eventos_;
};

}  // namespace explorar
