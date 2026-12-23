#!/usr/bin/env bash
# Acerta o RTC DS3231 do logger com a hora do notebook (grava em UTC; a tela e os nomes usam o fuso do firmware).
# Uso: ./scripts/acertar-relogio.sh [/dev/ttyUSB0]
set -eu
PORTA="${1:-/dev/ttyUSB0}"
[ -c "$PORTA" ] || { echo "Porta $PORTA não encontrada."; exit 1; }
stty -F "$PORTA" 115200 raw -echo
exec 3<>"$PORTA"
echo "Aguardando o ESP32 iniciar (abrir a porta costuma reiniciá-lo)..."
sleep 4
# descarta o que o ESP32 escreveu ao iniciar
while read -r -t 0.3 -u 3 _; do :; done
printf 'T%s\n' "$(date -u +%s)" >&3
for _ in 1 2 3 4 5 6; do
  if read -r -t 2 -u 3 linha; then
    case "$linha" in
      OK*|ERRO*) echo "$linha"; exit 0 ;;
    esac
  fi
done
echo "Sem resposta. Confira a porta e se o firmware do logger está gravado."
exit 1
