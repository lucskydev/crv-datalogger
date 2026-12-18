#!/bin/sh
# Liga a ponte CAN do ESP32 como interface can0 no Linux (SocketCAN), SÓ ESCUTA, 500 kbit/s.
# Uso: ./ponte-can.sh [/dev/ttyUSB0]
PORTA="${1:-/dev/ttyUSB0}"
sudo modprobe can_raw slcan 2>/dev/null
# Abrir a porta reinicia o ESP32 (DTR/RTS). Abre uma vez, espera o boot e desliga o hupcl
# para que a abertura seguinte (do slcand) não reinicie de novo.
sudo stty -F "$PORTA" 921600 raw -echo -hupcl
sleep 2
sudo slcand -l -s6 -S 921600 "$PORTA" can0
sudo ip link set can0 up
echo "can0 no ar (só escuta). Gravar:  candump -L can0 | tee carro.log"
