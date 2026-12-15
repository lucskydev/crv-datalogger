# CRV Logger — versão 0.1

Conexão com o adaptador ELM327 (YM1180) do Honda CR-V EXL 2011, inicialização, descoberta de PIDs,
console de depuração e teste de velocidade. Somente leitura (modo 01 e comandos AT de configuração).

## Compilar o APK pelo GitHub (sem instalar nada no notebook)

1. Crie um repositório no GitHub (privado serve) e envie **todos** os arquivos deste projeto,
   inclusive a pasta oculta `.github`. Mais fácil: GitHub Desktop, ou `git push` pelo terminal.
   O upload por arrastar e soltar no navegador pode ignorar pastas ocultas; confira se
   `.github/workflows/build.yml` apareceu no repositório.
2. Abra a aba **Actions**. A execução "Compilar APK" começa sozinha a cada envio
   (ou use **Run workflow**).
3. Quando ficar verde, entre na execução e baixe o artefato **CRVLogger-debug-apk** (um .zip com `app-debug.apk`).
4. Copie o APK para o telefone, ative "fontes desconhecidas" e instale.
5. Se a execução falhar, copie o erro do passo que ficou vermelho e envie na conversa.

O workflow instala o Gradle 8.5 e o JDK 17 sozinho; o projeto não usa o gradle wrapper.
Os testes unitários rodam depois do APK, e um teste falho não impede o download.

## Uso no carro

1. Pareie o adaptador nas configurações de Bluetooth do Android (PIN costuma ser 1234 ou 0000).
2. Ignição ligada (motor desligado serve para a primeira conexão), abra o app, escolha o adaptador e toque em **Conectar**.
3. Com o motor ligado e o carro **parado**, toque em **Teste de velocidade** (~30 s).
4. Na aba **Depuração**, toque em **Exportar**: o arquivo vai para `Download/CRV-Logger/`.
   Envie esse arquivo na conversa.

## O que não existe ainda

Gravação de CSV, GPS, eventos, serviço em primeiro plano, reconexão automática (0.2 a 0.5).
Se o Bluetooth cair, o app volta para "Desconectado" e é preciso conectar de novo.

## 0.1.1

- Cancelar a conexão agora aborta o `connect()` pendente.
- Após um timeout, o app ressincroniza com o adaptador antes do próximo comando.
- Protocolo sempre por busca automática (`ATSP0`); o `ATSP7` fixo falhou nos primeiros testes.
- Respostas multi-PID com quadro faltando são rejeitadas, em vez de interpretadas pela metade.
- Novo botão **Diagnóstico de ECUs** (liga `ATH1` e pede alguns PIDs) para ver qual ECU responde o quê.
- O log exportado mantém a lista de PIDs mesmo depois de desconectar.

## 0.1.2

- O diagnóstico de ECUs agora consulta cada ECU (11 e 1D) pelo endereço físico, com prazo fixo de 400 ms.
- A descoberta de PIDs junta os mapas de todas as ECUs que respondem.
- O teste de velocidade com vários PIDs não trata mais um PID sem resposta como falha do pedido inteiro.

## 0.2.0

- Aba **Gravação**: Iniciar/Parar, valores atuais com idade e contadores. Os arquivos ficam no armazenamento
  interno do app e o botão **Copiar última gravação para Download** leva a pasta para `Download/CRV-Logger/`.
- Cada gravação gera `<base>.csv` (colunas do Car Scanner mais `FLAG`), `<base>_eventos.csv`,
  `<base>_debug.log` e `<base>_meta.json`.
- Fila de PIDs por prazo: pedidos de até 3 PIDs, com no máximo 1 PID que só a ECU 11 (motor) responde.
- Descoberta de PIDs repete cada mapa 8 vezes e junta as respostas das duas ECUs.
- A busca da ECU é repetida até 3 vezes ao conectar.
- A gravação só funciona com o app aberto (o serviço em primeiro plano é a versão 0.4).

## 0.2.1

- O log de depuração também é gravado em disco e sobrevive a reinício do telefone e travamentos;
  o log exportado inclui o final da sessão anterior do app.
- A conexão Bluetooth tenta três formas (SPP padrão, SPP inseguro, canal 1) e registra o motivo de cada falha.
- Se a conexão falhar, a mensagem lembra de tirar o adaptador do conector OBD e colocar de novo.

## 0.2.2
- Gravação: o PID da ECU 11 (MAF, STFT, lambda, tempo desde a partida) agora vai sempre num pedido só dele, no máximo 1 vez por segundo. Na gravação 0.2.1, todo pedido que misturava ECU 11 e ECU 1D estourou o prazo (adaptador mudo por mais de 800 ms) e cada estouro custava ~2,3 s de ressincronização: só 41 leituras de rotação em 118 s.
- ATRV não roda durante a gravação (colidia com a fila e gravava lixo, como `410C0A500D00`) e só aceita resposta no formato `13.8V`.

## 0.3.0 (viagem)
- Serviço em primeiro plano com notificação e wake lock parcial: a gravação continua com a tela apagada (na 0.2.1 o Android 6 congelava o app).
- GPS do telefone durante a gravação: LATITUDE/LONGTITUDE preenchidas em todas as linhas e, a cada 1 s, linhas extras "Velocidade GPS" (km/h) e "Altitude GPS" (m) para comparar com a velocidade do OBD. Pede permissão de localização ao iniciar; sem ela grava como antes.

## 0.3.1
- O serviço em primeiro plano agora acompanha a conexão inteira, não só a gravação. Na viagem de 13/12 o app ficou conectado, mas sem gravar, e o Android o congelou (leitura de tensão a cada 5 a 13 min em vez de 30 s).
- Depois do diagnóstico por ECU o adaptador é reiniciado (ATZ + ATSP0). Nas duas gravações feitas logo depois do diagnóstico (0.2.1 e 0.3.0) o adaptador ficou mudo ou lento.

## 0.3.2
- Gravação automática: ao conectar e a ECU responder, o app começa a gravar sozinho (sem precisar tocar no botão).
- Parada automática: se a ECU ficar muda por 60 s (ignição desligada na chave), a gravação é fechada e salva, com o evento `PARADA_AUTO`. O app segue conectado, tenta a ECU a cada 15 s e começa uma gravação nova quando o carro for ligado de novo.
- Tocar em "Parar gravação" desliga o modo automático até reconectar ou tocar em "Iniciar gravação".
- O app pede a permissão de localização ao abrir.

## 0.3.3
- Cada pedido só leva PIDs cuja resposta cabe num quadro CAN (7 bytes úteis). Antes, pedidos de 3 PIDs tinham respostas em dois quadros (ex.: rotação + velocidade + MAP = 8 bytes) e o clone perdia o segundo quadro. Na gravação de 15/12 isso apareceu como "Resposta múltipla inesperada" e, depois de uns 40 s, o adaptador ficou mudo (sem diagnóstico nem teste de velocidade antes, o que descarta a hipótese da 0.3.1).
