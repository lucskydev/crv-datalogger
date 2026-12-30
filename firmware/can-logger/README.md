# Logger CAN autônomo (ESP32)

Grava no cartão microSD tudo o que passa no barramento CAN do CR-V, sem notebook. **Só escuta**: o ESP32 usa o modo listen-only e nunca transmite.

Esquema de ligação completo: documento `crv-logger-ligacao` do Project. Resumo:

| Módulo | Ligação |
|---|---|
| SN65HVD230 | CTX → GPIO 25, CRX → GPIO 26, CANH/CANL → OBD pinos 6/14, GND → OBD pino 5 |
| microSD (shield Wemos) | SCK → GPIO 18, MISO → GPIO 19, MOSI → GPIO 23, CS → GPIO 5 |
| OLED e RTC DS3231 (I2C) | SDA → GPIO 21, SCL → GPIO 22 |
| Botão | GPIO 4 e GND (pull-up interno) |

Tudo a 3,3 V. Alimentação pelo micro-USB (powerbank).

## Gravar
Baixe `can-logger-<versão>.bin` e grave em 0x0 (mesmo procedimento da ponte; veja `../can-bridge/README.md`):

    esptool --chip esp32 --port /dev/ttyUSB0 --baud 460800 write_flash 0x0 can-logger-<versão>.bin

## Primeira vez: acertar a hora
O RTC vem sem hora. Com o ESP32 no USB do notebook:

    ./scripts/acertar-relogio.sh /dev/ttyUSB0

O script envia `T<epoch>` (hora UTC do notebook). A tela mostra a hora local (fuso `FUSO_SEG`, padrão -3 h, em `platformio.ini`). A pilha do DS3231 guarda a hora com o aparelho desligado; só precisa repetir se a tela mostrar "HORA INVALIDA".

## Tela (OLED 128x64)
    4 101/ 85  35        (marcha, água, ATF e marca; letras 8x16 px, linhas 1 e 2)
    26/12 15:50:41
    CAN 1498 fps H73
    SD: Ok - 120 MB
    26154722.log
    E:+99 OBD:1 v0.5

- **Primeira linha:** marcha, temperatura do líquido de arrefecimento (°C), `/`, temperatura do ATF (°C) e número da marca do botão (até 99). Marcha: com a leitura Honda ativa mostra a **marcha real do câmbio** (1 a 5); sem ela, a estimada (P, R, N, D ou 1-5). `---` quando o dado não chega (ATF só aparece com a leitura Honda).
- Data e hora locais **com segundos**. Sem hora válida mostra `SEM HORA`.
- Na linha do CAN, `H73` é o andamento (em %) da varredura Honda; `H**` quando terminou. Não aparece se a exploração está desligada.
- Estado do cartão e **tamanho do arquivo atual**, nome do arquivo (ou `aguardando CAN`).
- Última linha: `E` soma os erros de gravação e os quadros perdidos (de `+99` em diante mostra `+99`), estado das consultas OBD e a versão. `OBD:1` consultando, `OBD:-` ligado mas esperando (barramento parado, motor sendo ligado), `OBD:0` desligado (jumper, comando `O0` ou compilado sem consultas) e `OBD:X` desligado sozinho por erros do CAN.
- O padrão é o driver SH1106 (`-DOLED_SH1106` em `platformio.ini`), que serviu na tela do Luc. Se a imagem sair deslocada ou com lixo na borda, tire essa linha para usar o driver SSD1306.

### Como a marcha é estimada
Pela relação rpm por km/h (rpm do ID `17C`, velocidade do ID `158`, seletor do ID `188`). Pelas relações de fábrica (1ª 2,785; 2ª 1,684; 3ª 1,128; 4ª 0,772; 5ª 0,592; diferencial 4,5:1) e pneu 225/65 R17, o esperado é 92, 55, 37, 25,5 e 19,5 rpm por km/h. As fronteiras no código (86, 54, 35 e 22,5) ficam acima do ponto médio porque o conversor de torque escorrega e sobe a relação. A marcha só muda depois de 0,4 s estável. Abaixo de 950 rpm (marcha lenta, conversor desacoplado) e abaixo de 4 km/h não há estimativa. **É uma estimativa**: na viagem de 26/12 os agrupamentos das 5 marchas apareceram bem separados, e a fronteira entre 4ª e 5ª (22,5) é a que mais oscila. O log guarda tudo, então dá para refazer a conta depois.

## Consultas OBD (a partir da 0.3)
Além de gravar tudo o que passa, o logger pergunta ao carro, 10 vezes por segundo, os mesmos dados padrão que o ELM327 já lia (serviço 01, pedido funcional `18DB33F1`, resposta de 8 bytes em `18DAF111` do motor ou `18DAF11D`). Os pedidos e as respostas ficam no `.LOG` como quadros normais; os pedidos têm ID `18DB33F1`.

- **PIDs (lista fixa, nada fora dela é enviado):** `04` carga, `05` temperatura do líquido, `06` correção de mistura curto prazo, `0B` pressão do coletor, `0C`/`0D` rpm e velocidade (para comparar com o CAN), `0E` avanço, `0F` ar de admissão, `10` MAF, `11` borboleta, `1F` tempo desde a partida, `33` pressão barométrica, `34` sensor A/F (lambda), `3C` catalisador, `42` tensão do módulo, `49`/`4A` pedal do acelerador D/E.
- **Ritmo:** ciclo de 2 s com 20 pedidos: `04 11 49 4A 0B 10 06 34` duas vezes, `05` e `0E` uma vez e dois lugares que rodam pelos lentos (`0F 42 33 3C 1F 0C 0D`, cada um a cada ~14 s).
- **Quando consulta:** só com o barramento ativo há pelo menos 3 s (a mesma regra que abre o arquivo) e com o motor desligado (rpm 0, só ignição) ou já ligado (500 rpm ou mais). Durante a partida e com a chave desligada não envia nada.
- **Proteções:** (1) jumper de **GPIO27 para GND** desliga a transmissão (vale ao ligar e também com o aparelho funcionando); sem o jumper as consultas ficam ligadas. (2) Se os contadores de erro do CAN chegarem a 96, o barramento cair ou houver 10 falhas de transmissão em 10 s, ele volta sozinho a só escuta (`OBD:X`) até reiniciar. (3) Comando serial `O0` também desliga. (4) Pedidos com retransmissão automática do controlador (perder a arbitragem é normal; o ID 18DB33F1 tem a menor prioridade do barramento). (5) Compilar com `-DOBD_CONSULTAS=0` gera um firmware que nunca transmite.
- **Serial (`?`, a cada 5 s):** mostra pedidos, respostas por ECU e, por PID, quantos pedidos/respostas e o último valor decodificado. A ECU do motor responde a cerca de 1/3 dos pedidos (visto no ELM327), então `sem_resp` alto é esperado para os PIDs só do motor (06, 10, 34, 0E…).
- Testes no PC: `g++ -std=c++11 -Wall -Wextra -I src test/test_obd.cpp src/obd.cpp -o /tmp/test_obd && /tmp/test_obd`.
- **Primeiro teste: carro parado**, chave em ON (e depois motor ligado), com o notebook no serial (115200). Confirme que aparecem respostas e que `OBD:X` não aparece.

## Leitura Honda do câmbio e patinação (a partir da 0.5)
A varredura de DIDs terminou (ECUs 11 e 1D, `2000-27FF`: 28 DIDs no motor, 21 no câmbio). A 0.5 só lê esses 49 DIDs (`-DHONDA_VARREDURA=1` volta a varrer).
- **Ritmo:** 1 pedido a cada 50 ms (20/s), 4 de cada 5 nos blocos rápidos (`1D:2201`, `1D:2221`, `11:2610`, `11:2612`, ~4 vezes por segundo cada) e 1 de cada 5 nos 45 restantes (cada um a cada ~11 s). Serial `R<ms>` muda o intervalo (30 a 300), por exemplo `R80`.
- **Remontagem:** a resposta do `2201` (39 bytes) é remontada no firmware. Campos usados (ver doc `crv-blocos-honda-decodificados`): marcha real (byte 28), rotação de entrada (11-12), saída (9-10), motor (7-8), ATF = byte 26 - 40.
- **Patinação:** com a marcha real em 1-5 e saída ≥ 300 rpm, compara entrada/saída com a relação de cada marcha (2,786 / 1,684 / 1,128 / 0,773 / 0,592). Ignora 1 s depois de trocar de marcha. Se o desvio passar de **3,0% por 500 ms** grava um quadro sintético no `.LOG`, **ID `7F0`** (11 bits): `byte0` 1 = início, 2 = fim; `byte1` marcha; `byte2-3` desvio atual e `byte4-5` pico (int16 big-endian, em 0,1%); `byte6-7` rotação de entrada. O evento termina quando volta a 2,0%.
- **Sem colisão com o serviço 01 (0.5.1):** a ECU ignora um pedido que chega enquanto atende outro. Na 0.5.0 os pedidos Honda (a cada 50 ms) e OBD padrão (a cada 100 ms) coincidiam e 34% dos Honda ficavam sem resposta. Agora um espera o outro: nenhum pedido sai se outro está em andamento ou saiu há menos de 20 ms.
- **Serial (`?`):** linha `CAMBIO marcha= entrada= saida= motor= atf= desvio= pico= eventos= blocos= intervalo=`; a lista de DIDs sai a cada 30 s.
- A patinação do conversor de torque não é avaliada (a entrada fica abaixo do motor quando ele desliza; o bit de travamento ainda não foi achado).

## Estado no cartão (a partir da 0.5.2)
O mesmo bloco de estado que sai na serial a cada 5 s (`v0.5.2 hora_utc=...`, `CAN`, `OBD`, `HONDA`, `CAMBIO`, lista de DIDs e PIDs) é anexado a cada **30 s** em `ESTADO.TXT` no cartão, com um cabeçalho `# AAAA-MM-DD HH:MM:SS hora_local arq=<arquivo .LOG>`. Assim não é preciso notebook nem o `serial-log.py` na viagem. O `.LOG` continua sendo a fonte principal; o `ESTADO.TXT` serve para conferir contadores (`sem_resp`, `arb_perdidas`, `perdas_hw`, `erros_sd`) e o resumo do câmbio.

## Exploração Honda (0.4)
Para descobrir dados que o ELM327 comum não mostra (rotação de entrada e saída do câmbio, embreagem do AWD, rodas, temperaturas), o logger faz **leituras do serviço 22** (`03 22 <DID hi> <DID lo>`, só leitura) às ECUs, em endereçamento físico (`18DA<ecu>F1`, resposta `18DAF1<ecu>`), e grava todos os pedidos e respostas no `.LOG`.

1. **Varredura:** DIDs `2000` a `27FF` de cada ECU que responde (começa com `11` motor e `1D` câmbio). Respostas negativas (`7F 22 31`) são normais e curtas; cada resposta positiva coloca o DID na lista do monitor.
2. **Monitor:** repete os DIDs que responderam (sementes: `2610 2612 2660` no motor e `2201 2221` no câmbio, até 48 no total). Durante a varredura 1 pedido em 3 é do monitor; depois só monitor.
3. **Sondagem de presença:** pede `F181` (identificação de software) a outros endereços (`10 13 15 18 1A 28 29 2B 40 58 5A 60 72`) no início e a cada 3 min. Quem responder (mesmo com negativa) entra na varredura.
4. **Respostas longas:** ao receber o primeiro quadro (`10 LL ...`) o logger manda o controle de fluxo `30 00 00` e espera 30 ms antes do próximo pedido.
- **Ritmo:** cerca de 12 pedidos por segundo (um por vez, timeout de 150 ms), além dos 10/s do serviço 01. A varredura completa leva uns 7 minutos por 2 ECUs.
- **Só leitura, lista fechada:** serviço 22 com DID `2000-27FF`, `F181` e `F112`. O `F190` (VIN) é proibido no código. Nunca envia `10`, `14`, `19`, `27`, `2E`, `31`, `3E`.
- **Mesmas proteções das consultas OBD:** jumper GPIO27, recuo automático por erros do CAN, `O0` desliga tudo. `H0` desliga só a exploração Honda. `-DHONDA_EXPLORAR=0` compila sem ela.
- **Serial (`?`):** linha `HONDA` (andamento, pedidos, positivas, negativas, sem resposta) e a lista de ECUs e DIDs encontrados, com tamanho e contagem. Para analisar, use `resumo-viagem.py` e `extrair-trecho.py`; os bytes brutos estão no `.LOG`.
- Testes no PC: `g++ -std=c++11 -Wall -Wextra -I src test/test_explorar.cpp src/explorar.cpp -o /tmp/test_explorar && /tmp/test_explorar`.

## Arquivos no cartão
- `DDHHMMSS.LOG`: um arquivo por "viagem", com o dia, hora, minuto e segundo (hora local) do primeiro quadro. Abre quando o barramento acorda (mais de 300 quadros/s) e fecha depois de 10 s abaixo disso. Com a chave desligada o CR-V continua mandando só o quadro `1DC` a 50/s por minutos; isso conta como ocioso. Se a hora estiver inválida, usa `S0000001.LOG`, `S0000002.LOG`...
- `MARCAS.TXT`: cada aperto no botão vira uma linha `numero;hora_local;epoch_utc;arquivo_log`. O `epoch_utc` é do mesmo relógio dos quadros, então dá para achar o instante exato no `.LOG`. Ao fechar cada log, uma linha `# fechado ...` registra quadros, bytes e perdas.

Formato do `.LOG` (igual ao `candump -L`, tempo em UTC): `(1798015632.123456) can0 17C#0123456789ABCDEF`. Serve direto nas ferramentas já usadas (`canplayer`, scripts de análise).

## Robustez
- Buffer de 96 KB entre o CAN e o cartão absorve as pausas do SD. Se estourar, a contagem de perdas na tela sobe.
- Dados são sincronizados no cartão a cada 1 s: se cortarem a energia, perde-se no máximo 1 s.
- Se o cartão falhar, o logger tenta remontá-lo a cada 2 s e abre um arquivo novo.
- O carimbo de tempo é do instante em que a tarefa lê o quadro (erro de alguns décimos de ms). O relógio interno é alinhado ao RTC na partida; a deriva típica é menor que 0,1 s por hora.

## Serial (115200 baud)
`T<epoch>` acerta o RTC, `?` mostra o estado, `O0` desliga todas as consultas, `H0` só a exploração Honda. A cada 5 s o firmware imprime uma linha de estado.

## Teste no PC
    g++ -std=c++11 -I src test/test_formato.cpp src/formato.cpp -o /tmp/test_formato && /tmp/test_formato

Compilado pelo GitHub Actions (`firmware.yml`, job `logger`). Ainda não testado com o hardware.
