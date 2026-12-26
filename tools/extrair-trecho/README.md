# extrair-trecho

Recorta uma janela de tempo dos logs brutos do CAN logger (cartão SD) para análise, sem precisar enviar GBs.

    python3 extrair-trecho.py /pasta/do/cartao --inicio 10:04:15 --fim 10:06:30

- Horas no fuso local (`--fuso`, padrão -3). Use `--data AAAA-MM-DD` ou escreva a data completa no `--inicio` se a viagem passar da meia-noite.
- `--ids 164,13A,324` mantém só esses IDs (o recorte fica muito menor).
- Repita `--inicio`/`--fim` em pares para várias janelas num só zip.
- A janela pode atravessar dois arquivos .LOG; a busca é binária, então é rápido mesmo em arquivos de centenas de MB.
- Saída: zip com um `.LOG` por janela (formato candump -L) e um `LEIAME.txt`.

Teste: `python3 teste_extrair.py`
