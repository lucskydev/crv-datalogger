# serial-log

Grava tudo o que o CRV Logger escreve na porta serial (o texto do `?`, `OBD ...`, `HONDA ...`, `CAMBIO ...`) num arquivo `.txt`, com data e hora do notebook em cada linha. Substitui o Monitor Serial do Arduino quando você quer guardar a saída para enviar junto com o `.LOG` e o `MARCAS.TXT`.

## Uso
```
pip install pyserial
python serial-log.py                        # acha a porta sozinho
python serial-log.py --porta COM3           # ou diga a porta
python serial-log.py --acertar-relogio      # também acerta o relógio do logger (envia T<epoch>)
```
- Feche o Monitor Serial do Arduino antes: só um programa usa a porta por vez.
- O arquivo sai como `serial-AAAAMMDD-HHMMSS.txt` na pasta atual (`--saida nome.txt` para escolher).
- O script não reinicia o ESP32 ao abrir a porta (DTR e RTS ficam desligados).
- Digite comandos e aperte Enter: `?` (estado), `O0` (desliga consultas), `H0` (desliga leitura Honda), `R80` (intervalo entre pedidos Honda em ms). Cada comando fica registrado no arquivo.
- Se o cabo sair, o script espera e reconecta. Ctrl+C encerra.
- Linhas que começam com `#` são avisos do próprio script, não do logger.

Teste: `python3 teste_serial.py`.
