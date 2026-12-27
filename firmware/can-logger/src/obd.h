// Consultas OBD-II padrão (serviço 01) do logger: lista fixa de PIDs, pedido, leitura e decodificação da resposta.
// Funções puras (sem Arduino), testáveis no PC. Só serviço 01 e só a lista abaixo; nada é enviado fora dela.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace obd {

// Pedido funcional (CAN de 29 bits, 500 kbps): vale para a ECU do motor (resposta 18DAF111) e a ECU 1D (18DAF11D).
static const uint32_t ID_PEDIDO = 0x18DB33F1;

// Só estes PIDs podem ser pedidos. São os que a ECU do CR-V declarou nos testes com o ELM327 (docs do projeto).
bool pidPermitido(uint8_t pid);

// Monta os 8 bytes de um pedido do serviço 01: 02 01 <pid> 00 00 00 00 00. Devolve false se o PID não é permitido.
bool montarPedido(uint8_t pid, uint8_t dados[8]);

struct Resposta {
    uint8_t ecu;     // último byte do ID de resposta (0x11 = motor, 0x1D)
    uint8_t pid;
    uint8_t n;       // bytes de dados (A, B, C, D)
    uint8_t d[4];
};

// Reconhece uma resposta de uma ECU a um pedido do serviço 01 (ID 18DAF1xx, "41 <pid> ...", quadro único).
bool lerResposta(uint32_t id, bool estendido, bool remoto, uint8_t dlc, const uint8_t* dados, Resposta& r);

// Converte a resposta em valor físico. Devolve false se o PID é desconhecido ou faltam bytes.
bool decodificar(const Resposta& r, float& valor, const char*& unidade);

// Agenda de pedidos: 20 posições por ciclo de 2 s (10 pedidos/s), mais uma rotação de PIDs lentos.
class Agenda {
public:
    Agenda() : pos_(0), lento_(0) {}
    uint8_t proximo();  // PID a pedir agora
    static const int PEDIDOS_POR_CICLO = 20;

private:
    uint8_t pos_;
    uint8_t lento_;
};

// Decide se o logger deve voltar ao modo só escuta, a partir da saúde do controlador CAN.
// contadores de erro do TWAI (0-255, passivo em 128), barramento fora do ar/recuperando, falhas de transmissão na janela.
bool devoRecuar(uint32_t contTx, uint32_t contRx, bool barramentoCaido, uint32_t falhasNaJanela);

}  // namespace obd
