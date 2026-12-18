# Ponte CAN para ESP32 (SLCAN)

Transforma um ESP32 DevKit (ESP-WROOM-32) com transceptor SN65HVD230 numa interface CAN USB para o notebook Linux.
**Por padrão só escuta**: o ESP32 não transmite nada no barramento do carro.

## Ligação
| ESP32 | Módulo SN65HVD230 |
|---|---|
| 3V3 | 3V3 |
| GND | GND |
| GPIO 25 | CTX (TX) — pode ficar desligado para só escutar |
| GPIO 26 | CRX (RX) |

CANH → pino 6 do conector OBD, CANL → pino 14, GND → pino 5 (ou 4). Tire o resistor R2 ("121") do módulo.
Notebook na bateria.

## Gravar o firmware
Baixe `can-bridge-<versão>.bin` da release e grave em 0x0:

    pip install esptool
    python -m esptool --chip esp32 --port /dev/ttyUSB0 --baud 460800 write_flash 0x0 can-bridge-<versão>.bin

Se não entrar em modo de gravação, segure o botão BOOT enquanto aparece "Connecting...".

## Usar no Linux
    sudo apt install can-utils
    ./scripts/ponte-can.sh /dev/ttyUSB0
    candump -L can0 | tee carro.log      # grava tudo, com hora
    candump -ta can0                       # ver ao vivo

O CR-V usa CAN de 29 bits a 500 kbit/s (medido pelo ELM327: protocolo 7). Para desligar: `sudo ip link set can0 down; sudo pkill slcand`.

## Protocolo
SLCAN (Lawicel): `S6` 500k, `O` abrir, `L` abrir só escuta, `C` fechar, `Z1` tempo, `F` estado, `V` versão. Quadros: `t`/`T`/`r`/`R`.
`O` também abre só escutando, a menos que o firmware seja compilado com `-DPERMITIR_TX=1`. O LED da placa (GPIO 2) acende com o barramento aberto.
Serial a 921600 baud. O comando `F` devolve bit 0x08 se faltou fila (quadros perdidos) e 0x01 se o USB não deu conta.

## Teste do protocolo no PC
    g++ -std=c++11 -I src test/test_slcan.cpp src/slcan.cpp -o /tmp/test_slcan && /tmp/test_slcan

Compilado pelo GitHub Actions (`firmware.yml`). Ainda não testado com o ESP32 de verdade.
