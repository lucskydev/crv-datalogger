# resumo-viagem

Reduz os logs brutos do CAN logger (cartão SD, centenas de MB ou GB) a um pacote pequeno (~10–15 MB) para análise.

## Uso

    python3 resumo-viagem.py /caminho/do/cartao --gpx trajeto.gpx

Opcionais: `--saida pacote.zip`, `--fuso -3`, `--gps-ocultar-km N` (esconde os primeiros e últimos N km do GPS, para não expor casa/destino), `--trechos 50`, `--janela 10`, `--max-trechos-mb 80`, `--sem-numpy`.

Só usa a biblioteca padrão do Python 3. Com numpy (`sudo apt install python3-numpy`) acrescenta estatísticas de palavras de 16 bits.

## O que vai no zip

- `resumo.txt`: visão geral (distância, velocidades, rpm, temperaturas, marchas, saúde do barramento)
- `sinais_1hz.csv`: sinais decodificados, 1 linha por segundo (com colunas `gps_*` se houver GPX)
- `obd_1hz.csv` (só com firmware 0.3 ou mais novo): valores decodificados das consultas OBD do logger, 1 linha por segundo, e no `resumo.txt` uma tabela por PID. Quadros de 29 bits (pedidos `18DB33F1` e respostas `18DAF1xx`) não entram na checagem de checksum.
- `bytes_por_minuto.csv`, `saude_por_minuto.csv`, `eventos.csv`, `meta.json`, `MARCAS.TXT`
- `trechos/*.LOG`: trechos brutos de ±10 s ao redor de marcas, anomalias, acelerações/frenagens fortes, picos de rpm, temperatura máxima e trocas de marcha sob carga

Com ~38 milhões de quadros (viagem de 6–7 h) deve levar de 1 a 2 minutos.

## Teste

    python3 teste_resumo.py
