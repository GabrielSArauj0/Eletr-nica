# Detector de Gás com ESP32 + MQ-2

Projeto da disciplina **Eletrônica 1**.

**Autores:** Gabriel Soares de Araújo e Nykollas de Souza Lima

Detector de gás simples que lê um sensor MQ-2 com um ESP32, classifica o nível de gás (Seguro / Atenção / Perigo), aciona LED e buzzer, mostra tudo em um **dashboard web** em tempo real, permite acompanhar as leituras por um **script Python** no computador e envia **alertas no Telegram** através de um webhook para o **n8n**.

---

## Sumário

1. [Visão geral](#1-visão-geral)
2. [Arquivos do projeto](#2-arquivos-do-projeto)
3. [Materiais](#3-materiais)
4. [Montagem do circuito](#4-montagem-do-circuito)
5. [Passo 1: Preparar o Arduino IDE (Linux)](#5-passo-1-preparar-o-arduino-ide-linux)
6. [Passo 2: Configurar e gravar o firmware no ESP32](#6-passo-2-configurar-e-gravar-o-firmware-no-esp32)
7. [Passo 3: Usar o dashboard web](#7-passo-3-usar-o-dashboard-web)
8. [Passo 4: Usar o script Python](#8-passo-4-usar-o-script-python)
9. [Passo 5: Configurar o n8n e o Telegram](#9-passo-5-configurar-o-n8n-e-o-telegram)
10. [Testando o projeto](#10-testando-o-projeto)
11. [Calibração dos limites](#11-calibração-dos-limites)
12. [Como o sistema funciona por dentro](#12-como-o-sistema-funciona-por-dentro)
13. [Solução de problemas](#13-solução-de-problemas)
14. [Limitações e segurança](#14-limitações-e-segurança)
15. [Simulação no Tinkercad](#15-simulação-no-tinkercad)

---

## 1. Visão geral

```
                     cabo USB (energia + dados)
 ┌──────────┐      ┌────────────────────────────┐      ┌───────────────────┐
 │  MQ-2    │─────▶│          ESP32             │─────▶│  Notebook         │
 │ (sensor) │ AOUT │ lê, classifica, alerta     │ USB  │  leitor_gas.py    │
 └──────────┘      │ LED / buzzer               │      └───────────────────┘
                   │                            │
                   │  servidor web (Wi-Fi)  ────┼─────▶ Navegador (dashboard)
                   │                            │
                   │  webhook (Wi-Fi)       ────┼─────▶ n8n ─────▶ Telegram
                   └────────────────────────────┘
```

O ESP32 faz todo o trabalho principal sozinho. O computador e o n8n são "extras" para visualizar e receber alertas.

| Recurso | Precisa de Wi-Fi? | Precisa do computador? |
|---|---|---|
| Leitura, LED e buzzer | Não | Não (só energia USB) |
| Script Python | Não | Sim (cabo USB) |
| Dashboard web | Sim (mesma rede) | Só um navegador |
| Alerta no Telegram | Sim (com internet) | Não |

---

## 2. Arquivos do projeto

| Arquivo | Onde roda | Para que serve |
|---|---|---|
| `detector_gas_esp32_web.ino` | ESP32 | Firmware completo: sensor, alertas, dashboard e webhook |
| `leitor_gas.py` | Computador | Lê as leituras pela USB, classifica e opcionalmente grava em CSV |
| `n8n_workflow_alerta_gas.json` | n8n | Fluxo com roteamento por evento (`Switch`) que envia os alertas no Telegram |
| `docker-compose.yml` | Computador | Sobe o n8n localmente via Docker com volume persistente na porta `5678` |
| `README.md` | n/d | Este guia |

---

## 3. Materiais

- 1x ESP32 (ex.: ESP32-WROOM-32 DevKit)
- 1x sensor de gás **MQ-2** (módulo com saída analógica AOUT)
- 1x protoboard e jumpers
- 1x resistor de **10 kΩ** e 1x resistor de **20 kΩ** (divisor de tensão)
- 1x LED externo + resistor de **220 Ω** (opcional: o ESP32 já tem um LED embutido no GPIO2 na maioria dos DevKits)
- 1x buzzer **ativo** (opcional)
- 1x cabo USB **de dados** (cabos só de carga não funcionam)
- Computador com Arduino IDE e Python 3

---

## 4. Montagem do circuito

Monte com o ESP32 **desconectado** do USB.

| Do componente | Para o ESP32 |
|---|---|
| MQ-2 **VCC** | **VIN** (5V) |
| MQ-2 **GND** | **GND** |
| MQ-2 **AOUT** | divisor de tensão (veja abaixo) → **GPIO34** |
| LED (via resistor 220 Ω) | **GPIO2** → GND |
| Buzzer ativo (+) | **GPIO4** (o outro terminal no GND) |

### Divisor de tensão (obrigatório)

O MQ-2 é alimentado com 5V, então o AOUT pode chegar perto de 5V. Os pinos do ESP32 suportam **no máximo 3,3V** e podem queimar. Use um divisor:

```
AOUT ──[ 10 kΩ ]──┬── GPIO34
                  │
               [ 20 kΩ ]
                  │
                 GND
```

Com isso, a tensão máxima no GPIO34 fica por volta de 3,3V.

---

## 5. Passo 1: Preparar o Arduino IDE (Linux)

**1. Instale o Arduino IDE 2.x** (AppImage em arduino.cc ou Flatpak).

**2. Adicione o suporte ao ESP32:**
- Arquivo > Preferências > "URLs adicionais para Gerenciadores de Placas", cole:
  `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
- Ferramentas > Placa > Gerenciador de Placas, procure **esp32** (Espressif Systems) e instale.
- Ferramentas > Placa, escolha **ESP32 Dev Module**.

**3. Permissão para usar a porta serial:**

```bash
sudo usermod -a -G dialout $USER
```

Saia da sessão e entre de novo (ou reinicie). No Arch/Manjaro o grupo é `uucp`.

**4. (Ubuntu/Debian/Mint) Remova o brltty**, que pode "roubar" a porta de chips CH340:

```bash
sudo apt remove brltty
```

**5. Confira a porta** com o ESP32 plugado:

```bash
ls /dev/ttyUSB* /dev/ttyACM*
```

Normalmente aparece `/dev/ttyUSB0`. Se não aparecer nada, rode `dmesg | tail` e troque o cabo.

---

## 6. Passo 2: Configurar e gravar o firmware no ESP32

**1.** Abra `detector_gas_esp32_web.ino` no Arduino IDE (se ele perguntar para criar uma pasta com o mesmo nome, aceite).

**2.** No topo do código, edite a seção **CONFIGURAÇÕES**:

```cpp
const char* WIFI_SSID = "SUA_REDE_WIFI";      // nome do seu Wi-Fi
const char* WIFI_PASS = "SUA_SENHA_WIFI";     // senha do Wi-Fi
const char* N8N_WEBHOOK_URL = "";             // preencha no Passo 5
```

> **Importante:** o ESP32 só conecta em redes Wi-Fi de **2,4 GHz**. Redes de 5 GHz não funcionam.

**3.** Em Ferramentas, selecione a placa (**ESP32 Dev Module**) e a porta (`/dev/ttyUSB0`).

**4.** Clique em **Upload**. Se travar em `Connecting...`, segure o botão **BOOT** da placa até começar a gravar.

**5.** Abra o **Monitor Serial** (Ferramentas > Monitor Serial) em **115200 baud**. Você deve ver algo como:

```
Conectando ao Wi-Fi.....
Conectado! Abra no navegador: http://192.168.0.45
Também disponível em: http://detector-gas.local
Aquecendo o sensor MQ-2 (20 s)...
GAS:312
GAS:315
```

Anote o **IP** que apareceu. Depois feche o Monitor Serial.

**Sem Wi-Fi?** Se a conexão falhar em 15 segundos, o ESP32 cria a própria rede **`DetectorGas`** (senha `12345678`). Conecte o notebook nela e abra `http://192.168.4.1`. Nesse modo o dashboard funciona, mas o webhook não (sem internet).

---

## 7. Passo 3: Usar o dashboard web

Com o ESP32 ligado e o notebook na **mesma rede Wi-Fi**, abra no navegador:

- `http://<IP do ESP32>` (o IP do Monitor Serial), ou
- `http://detector-gas.local`

O dashboard mostra:

- **Leitura atual** (0 a 4095) e o **estado** em cores: cinza (aquecendo), verde (seguro), amarelo (atenção), vermelho (perigo)
- **Gráfico** dos últimos 2 minutos, com linhas tracejadas nos limites
- **Limites editáveis**: altere os valores e clique em *Salvar limites*. Eles ficam gravados no ESP32 e continuam após desligar.
- **Webhook**: campo para editar e salvar a URL do n8n na flash do ESP32 (sem regravar o firmware), status do último envio e botão *Enviar teste*

O dashboard não depende do Python nem do n8n.

---

## 8. Passo 4: Usar o script Python

O script lê as leituras pelo **cabo USB** e mostra no terminal.

**1. Instale a dependência:**

```bash
pip install pyserial
```

Se o sistema reclamar de "externally managed environment", use `sudo apt install python3-serial`, ou crie um ambiente virtual (`python3 -m venv venv && source venv/bin/activate`).

**2. Feche o Monitor Serial do Arduino IDE.** Só um programa pode usar a porta por vez.

**3. Rode:**

```bash
python3 leitor_gas.py                       # detecta a porta sozinho
python3 leitor_gas.py -p /dev/ttyUSB0       # ou informe a porta
python3 leitor_gas.py --csv leituras.csv    # também grava as leituras em CSV
```

Saída esperada:

```
Lendo /dev/ttyUSB0 a 115200 baud. Pressione Ctrl+C para sair.

12:30:01   312  ██░░░░░░░░░░░░░░░░░░░░░░░░░░░░  Seguro
12:30:02  1250  █████████░░░░░░░░░░░░░░░░░░░░░  Atenção
12:30:03  2300  ████████████████░░░░░░░░░░░░░░  PERIGO - possível vazamento de gás!
```

> Os limites do script (`LIMITE_BAIXO = 800` e `LIMITE_MEDIO = 2000`) devem ser **iguais** aos do ESP32. Se você os mudar no dashboard, ajuste também no topo do `leitor_gas.py`.

O arquivo CSV (`data_hora, leitura, status`) pode ser aberto no Excel/LibreOffice para gerar gráficos para o relatório.

---

## 9. Passo 5: Configurar o n8n e o Telegram

### 9.1 Criar o bot no Telegram

1. No Telegram, converse com **@BotFather** e envie `/newbot`. Siga as instruções e guarde o **token** que ele fornecer.
2. Procure o bot que você criou e envie qualquer mensagem para ele (ex.: "oi"). O bot só consegue escrever para quem já falou com ele.
3. Converse com **@userinfobot** para descobrir o seu **chat ID** (um número).

### 9.2 Subir o n8n localmente (Docker) e importar o fluxo

1. Na pasta do projeto, suba o n8n local com volume persistente:
   ```bash
   docker compose up -d
   ```
2. Abra `http://localhost:5678` no navegador e crie sua conta local.
3. Crie um workflow novo, vá no menu **`...` > Import from File** e selecione `n8n_workflow_alerta_gas.json`.
   - O fluxo já trata os 5 eventos (`perigo`, `lembrete`, `atencao`, `normalizado`, `teste`) em ramos separados via nó **Classificar Evento (`Switch`)**, convergindo em um único nó **Telegram**.
4. Abra o nó **Webhook**:
   - Confira se **HTTP Method** está em **`POST`** e se **Path** está como **`detector-gas`** (algumas versões do n8n substituem o path por um código aleatório ao importar).
   - Em **Webhook URLs > Production URL**, confirme o final `/webhook/detector-gas`.
5. Abra o nó **Telegram**:
   - Crie a credencial colando o **token** do bot.
   - Troque `SEU_CHAT_ID_AQUI` pelo seu **chat ID**.
6. Salve (`Ctrl+S`) e clique em **Publish** (ou ative a chave **Active**) no canto superior direito.

> A **Test URL** só funciona enquanto o n8n está esperando um evento de teste. Use sempre a **Production URL** no ESP32, com o fluxo publicado/ativo.

### 9.3 Configurar a URL no ESP32

Você pode configurar a URL do webhook direto pelo **dashboard web** do ESP32 (recomendado — fica salva na memória flash e permite trocar de IP sem regravar a placa):

1. Descubra o IP do notebook na rede (`hostname -I`) e confira se o firewall libera a porta `5678` (`sudo ufw allow 5678/tcp`).
2. Abra o dashboard do ESP32 (`http://<IP do ESP32>`), informe no card **Webhook**:
   ```
   http://<IP_DO_NOTEBOOK>:5678/webhook/detector-gas
   ```
3. Clique em **Salvar URL** e depois em **Enviar teste**.

*(Opcional: também é possível definir um valor inicial padrão em `N8N_WEBHOOK_URL` no topo do `.ino` antes de gravar.)*

### 9.4 Quando o ESP32 envia o webhook

| Evento | Quando | Mensagem |
|---|---|---|
| `atencao` | Passou de Seguro para Atenção | ⚠️ Atenção: nível de gás elevado |
| `perigo` | Entrou na faixa de Perigo | 🚨 PERIGO: possível vazamento de gás! |
| `lembrete` | A cada 60 s enquanto continua em Perigo | 🚨 Gás ainda em nível de PERIGO |
| `normalizado` | Voltou ao Seguro | ✅ Ambiente normalizado |
| `teste` | Botão "Enviar teste" do dashboard | 🧪 Teste do webhook |

Exemplo do JSON enviado:

```json
{
  "dispositivo": "detector-gas",
  "evento": "perigo",
  "estado": "PERIGO",
  "valor": 2300,
  "limite_baixo": 800,
  "limite_medio": 2000,
  "ip": "192.168.0.45",
  "uptime_s": 1234,
  "mensagem": "🚨 PERIGO: possível vazamento de gás! Leitura: 2300 (limite: 2000)"
}
```

Você pode expandir o fluxo no n8n: filtrar por `evento`, mandar e-mail, registrar em planilha, etc.

---

## 10. Testando o projeto

1. **Energize:** conecte o USB. O LED pisca por 20 s (aquecimento do sensor).
2. **Ar limpo:** veja no dashboard (ou no terminal) o valor com o ambiente sem gás. Anote-o.
3. **Provoque uma leitura**, em local ventilado:
   - Isqueiro a gás **sem acender**: aperte o botão e solte um pouco de gás a 5-10 cm do sensor.
   - Álcool em gel num algodão perto do sensor.
   - Fumaça de um palito de fósforo recém-apagado.
4. **Observe:** o valor sobe, o estado muda, o LED acende e, em Perigo, o buzzer toca e chega a mensagem no Telegram.
5. **Afaste a fonte:** a leitura cai devagar (segundos a minutos). Isso é normal no MQ-2. Quando voltar ao Seguro, chega a mensagem "normalizado".

> ⚠️ **Nunca acenda chama perto do sensor ou do gás.**

---

## 11. Calibração dos limites

Os valores padrão (**800** para Atenção e **2000** para Perigo) são só um ponto de partida. Eles dependem do sensor, da temperatura/umidade, do divisor de tensão e do gás.

1. Observe a leitura em **ar limpo** (ex.: ~300). O limite de **Atenção** deve ficar bem acima disso.
2. Provoque uma leitura com o isqueiro e veja o **pico** (ex.: ~2500). O limite de **Perigo** deve ficar abaixo desse pico.
3. Ajuste os valores no dashboard (*Salvar limites*) e atualize também o `leitor_gas.py`.

Sensor novo ou parado há muito tempo pode mostrar valores altos nos primeiros minutos (queima inicial). Deixe-o ligado alguns minutos antes de calibrar.

---

## 12. Como o sistema funciona por dentro

**Sensor MQ-2:** a resistência do sensor diminui conforme a concentração de gás aumenta. O módulo converte isso em uma tensão no pino AOUT: quanto mais gás, maior a tensão.

**Leitura:** o ADC do ESP32 (12 bits) converte a tensão em um número de 0 a 4095. O firmware lê o sensor 10 vezes e usa a média para reduzir ruído.

**Classificação:**

| Leitura (ADC) | Estado | LED | Buzzer |
|---|---|---|---|
| abaixo de 800 | Seguro | apagado | desligado |
| 800 a 1999 | Atenção | aceso | desligado |
| 2000 ou mais | Perigo | aceso | ligado |

**Histerese:** para *sair* de um estado, a leitura precisa cair 50 pontos abaixo do limite. Isso evita que o estado fique "piscando" quando o valor oscila perto do limite.

**Endpoints do servidor web** (úteis para depuração):

| Rota | O que faz |
|---|---|
| `/` | Página do dashboard |
| `/api/dados` | JSON com leitura, estado, limites, URL do webhook e histórico |
| `/api/limites?baixo=800&medio=2000` | Altera e salva os limites |
| `/api/webhook` | (`POST` com `url=...`) Altera e salva a URL do webhook na flash |
| `/api/teste-webhook` | Dispara um webhook de teste |

---

## 13. Solução de problemas

| Problema | O que fazer |
|---|---|
| `Permission denied` em `/dev/ttyUSB0` | `sudo usermod -a -G dialout $USER` e reinicie a sessão |
| Porta não aparece | Troque o cabo (precisa ser de dados), rode `dmesg \| tail`, remova o `brltty` |
| Upload trava em `Connecting...` | Segure o botão **BOOT** durante o upload |
| Python: "porta ocupada" / "acesso negado" | Feche o Monitor Serial do Arduino IDE |
| ESP32 não conecta no Wi-Fi | Use rede de **2,4 GHz** e confira nome e senha; ele cairá no modo AP `DetectorGas` |
| `detector-gas.local` não abre | Use o IP direto (veja no Monitor Serial); no Linux, confira se o `avahi-daemon` está ativo |
| Webhook falha (código negativo ou 404) | Confira a URL, se o fluxo está **ativo** e se está usando a **Production URL** |
| Webhook falha com n8n local | Use o IP do notebook (não `localhost`) e libere a porta 5678 no firewall |
| Mensagem não chega no Telegram | Mande uma mensagem ao bot antes; confira token e chat ID no nó Telegram |
| LED acende sem gás | Recalibre os limites (Seção 11); deixe o sensor aquecer mais tempo |
| Leitura sempre 4095 ou sempre 0 | Revise as ligações e o divisor de tensão; confira o GND em comum |
| Leituras muito oscilantes | Verifique conexões soltas na protoboard; aguarde o sensor estabilizar |

---

## 14. Limitações e segurança

- O MQ-2 **não é seletivo**: reage a GLP, metano, fumaça, álcool, hidrogênio, etc. e não identifica qual gás é.
- A leitura é afetada por **temperatura e umidade** e a resposta é lenta para voltar ao normal.
- Este projeto é **didático**. Não deve ser usado como único sistema de segurança contra vazamentos reais. Para isso, use detectores certificados.
- O dashboard **não tem senha**: qualquer pessoa na mesma rede pode abri-lo e alterar os limites.
- O envio por HTTPS usa `setInsecure()` (não valida o certificado do servidor). É aceitável para um trabalho acadêmico, mas não para produção.
- Não coloque a senha do Wi-Fi nem a URL do webhook em repositórios públicos.

---

## 15. Simulação no Tinkercad

O Tinkercad Circuits **não tem a placa ESP32**. Para simular, é possível usar um **Arduino Uno** com o componente "Gas Sensor":

- O ADC do Uno é de **10 bits** (0 a 1023), então os limites devem ser proporcionais (ex.: 200 e 500).
- O Monitor Serial do Tinkercad roda no navegador e **não** expõe uma porta real, então o `leitor_gas.py` só funciona com o ESP32 físico.
- Dashboard, Wi-Fi e webhook não existem na simulação.

A simulação serve apenas para demonstrar a lógica de leitura e classificação. O projeto completo é o descrito neste README.

---

**Disciplina:** Eletrônica 1 · **Autores:** Gabriel Soares de Araújo e Nykollas de Souza Lima
