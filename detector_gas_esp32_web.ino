/*
  Detector de Gás com ESP32 + MQ-2  —  versão com Dashboard Web e Webhook (n8n)
  Disciplina: Eletrônica 1
  Autores: Gabriel Soares de Araújo e Nykollas de Souza Lima

  O que este código faz:
    1. Lê o sensor MQ-2 (GPIO34) e classifica: SEGURO / ATENCAO / PERIGO.
    2. Aciona LED (GPIO2) e buzzer (GPIO4) localmente.
    3. Imprime "GAS:<valor>" na serial (compatível com o script Python).
    4. Serve um dashboard web em tempo real (abra o IP do ESP32 no navegador).
    5. Envia um webhook (POST JSON) para o n8n quando o estado muda,
       para o n8n mandar o alerta no Telegram.

  Ligações:
    MQ-2 VCC  -> VIN (5V)
    MQ-2 GND  -> GND
    MQ-2 AOUT -> divisor de tensão (10k em série + 20k ao GND) -> GPIO34
    LED       -> GPIO2   |   Buzzer ativo (opcional) -> GPIO4

  Sem bibliotecas externas: usa só o que já vem no pacote "esp32" do Arduino IDE.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ESPmDNS.h>
#include <Preferences.h>

// =====================================================================
//  CONFIGURAÇÕES — EDITE AQUI
// =====================================================================
const char* WIFI_SSID = "SUA_REDE_WIFI";
const char* WIFI_PASS = "SUA_SENHA_WIFI";

// URL inicial padrão do webhook do n8n (use a "Production URL"). Deixe "" para configurar pelo dashboard.
// Também pode ser alterada e salva direto na página web do ESP32 (memória flash).
// Ex.: "https://seu-n8n.exemplo.com/webhook/detector-gas"
// Ex. n8n local: "http://192.168.0.10:5678/webhook/detector-gas"
const char* N8N_WEBHOOK_URL = "";

const char* DEVICE_NAME = "detector-gas";   // acessível em http://detector-gas.local

// Se o Wi-Fi não conectar em 15 s, o ESP32 cria esta rede própria (modo AP).
// Conecte o notebook nela e abra http://192.168.4.1
const char* AP_SSID = "DetectorGas";
const char* AP_PASS = "12345678";           // mínimo 8 caracteres

// =====================================================================
//  PINOS E PARÂMETROS
// =====================================================================
#define MQ2_PIN     34
#define LED_PIN     2
#define BUZZER_PIN  4

const unsigned long TEMPO_AQUECIMENTO_MS = 20000;  // aquecimento do MQ-2
const unsigned long INTERVALO_MS         = 500;    // intervalo entre leituras
const int           N_AMOSTRAS           = 10;     // amostras na média
const int           HISTERESE            = 50;     // evita "pisca-pisca" no limite
const unsigned long REENVIO_PERIGO_MS    = 60000;  // lembrete a cada 60 s em perigo
const int           HIST_N               = 240;    // 240 leituras = 2 min de gráfico

// =====================================================================
//  ESTADO GLOBAL
// =====================================================================
enum Estado { AQUECENDO, SEGURO, ATENCAO, PERIGO };
const char* NOMES[] = { "AQUECENDO", "SEGURO", "ATENCAO", "PERIGO" };

int limiteBaixo = 800;     // valores padrão; podem ser alterados no dashboard
int limiteMedio = 2000;
String webhookUrl = "";    // carregado da memória flash (Preferences); editável no dashboard

Estado estado = AQUECENDO;
int valorAtual = 0;

uint16_t hist[HIST_N];
int histIdx = 0;
int histCount = 0;

bool modoAP = false;
int ultimoCodigoWebhook = 0;          // 0 = nenhum envio ainda
unsigned long ultimoEnvioPerigo = 0;
unsigned long ultimaLeitura = 0;
unsigned long ultimaTentativaWiFi = 0;

WebServer server(80);
Preferences prefs;

// =====================================================================
//  PÁGINA DO DASHBOARD (HTML/CSS/JS guardado na memória flash)
// =====================================================================
const char PAGINA[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Detector de Gás</title>
<style>
  :root{--bg:#f4f5f7;--card:#fff;--txt:#1b1d21;--muted:#6b7280;--line:#e3e5e9;--ok:#1D9E75;--warn:#EF9F27;--bad:#E24B4A;--idle:#888}
  @media (prefers-color-scheme:dark){:root{--bg:#14161a;--card:#1e2126;--txt:#eceef1;--muted:#9aa1ab;--line:#2f343b}}
  *{box-sizing:border-box}
  body{margin:0;background:var(--bg);color:var(--txt);font-family:system-ui,Segoe UI,Roboto,sans-serif}
  main{max-width:860px;margin:0 auto;padding:16px}
  h1{font-size:20px;margin:8px 0 16px}
  .card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;margin-bottom:14px}
  .topo{display:flex;align-items:center;justify-content:space-between;gap:16px;flex-wrap:wrap}
  .valor{font-size:56px;font-weight:700;line-height:1}
  .rotulo{color:var(--muted);font-size:13px}
  .badge{display:inline-block;padding:8px 18px;border-radius:999px;color:#fff;font-weight:700;font-size:18px;background:var(--idle)}
  canvas{width:100%;height:260px;display:block}
  .linha{display:flex;gap:12px;flex-wrap:wrap;align-items:end}
  label{font-size:13px;color:var(--muted);display:block;margin-bottom:4px}
  input{width:110px;padding:8px;border-radius:8px;border:1px solid var(--line);background:var(--bg);color:var(--txt);font-size:15px}
  input.url{width:100%;min-width:240px}
  .grow{flex:1;min-width:240px}
  .mb{margin-bottom:10px}
  button{padding:9px 16px;border:0;border-radius:8px;background:#378ADD;color:#fff;font-size:14px;cursor:pointer}
  button.sec{background:var(--muted)}
  .msg{font-size:13px;color:var(--muted);margin-top:8px;min-height:18px}
  h2{font-size:15px;margin:0 0 12px}
  .rodape{font-size:12px;color:var(--muted);text-align:center;margin:8px 0 24px}
</style>
</head>
<body>
<main>
  <h1>Detector de Gás — ESP32 + MQ-2</h1>

  <div class="card topo">
    <div>
      <div class="rotulo">Leitura do sensor (0 a 4095)</div>
      <div class="valor" id="valor">--</div>
    </div>
    <div><span class="badge" id="estado">conectando...</span></div>
  </div>

  <div class="card">
    <h2>Últimas leituras (2 minutos)</h2>
    <canvas id="grafico"></canvas>
  </div>

  <div class="card">
    <h2>Limites de classificação</h2>
    <div class="linha">
      <div><label for="baixo">Atenção a partir de</label><input id="baixo" type="number" min="1" max="4094"></div>
      <div><label for="medio">Perigo a partir de</label><input id="medio" type="number" min="2" max="4095"></div>
      <button id="salvar">Salvar limites</button>
    </div>
    <div class="msg" id="msgLimites"></div>
  </div>

  <div class="card">
    <h2>Webhook (n8n → Telegram)</h2>
    <div class="linha mb">
      <div class="grow">
        <label for="webhookUrl">URL do webhook (Production URL do n8n)</label>
        <input class="url" id="webhookUrl" type="url" placeholder="http://192.168.0.10:5678/webhook/detector-gas">
      </div>
      <button id="salvarWebhook">Salvar URL</button>
    </div>
    <div class="linha">
      <div class="rotulo" id="statusWebhook">--</div>
      <button class="sec" id="testar">Enviar teste</button>
    </div>
    <div class="msg" id="msgWebhook"></div>
  </div>

  <div class="rodape" id="rodape"></div>
</main>

<script>
const $ = id => document.getElementById(id);
const COR = {AQUECENDO:'#888', SEGURO:'#1D9E75', ATENCAO:'#EF9F27', PERIGO:'#E24B4A'};
const TXT = {AQUECENDO:'Aquecendo sensor...', SEGURO:'Seguro', ATENCAO:'Atenção', PERIGO:'PERIGO'};
let ultimo = null;
let urlEditada = false;

function desenhar(h, baixo, medio){
  const c = $('grafico'), dpr = window.devicePixelRatio || 1;
  const w = c.clientWidth, ht = c.clientHeight;
  c.width = w * dpr; c.height = ht * dpr;
  const g = c.getContext('2d'); g.scale(dpr, dpr);
  const css = getComputedStyle(document.documentElement);
  const muted = css.getPropertyValue('--muted').trim(), line = css.getPropertyValue('--line').trim();
  const L = 40, R = 8, T = 8, B = 8, MAXY = 4095;
  const Y = v => T + (ht - T - B) * (1 - v / MAXY);
  const X = i => L + (w - L - R) * (h.length < 2 ? 0 : i / (h.length - 1));

  g.font = '11px system-ui'; g.textBaseline = 'middle'; g.lineWidth = 1;
  [0, 1024, 2048, 3072, 4095].forEach(v => {
    g.strokeStyle = line; g.beginPath(); g.moveTo(L, Y(v)); g.lineTo(w - R, Y(v)); g.stroke();
    g.fillStyle = muted; g.textAlign = 'right'; g.fillText(v, L - 6, Y(v));
  });
  g.setLineDash([6, 4]); g.lineWidth = 1.5;
  [[baixo, '#EF9F27'], [medio, '#E24B4A']].forEach(([v, cor]) => {
    g.strokeStyle = cor; g.beginPath(); g.moveTo(L, Y(v)); g.lineTo(w - R, Y(v)); g.stroke();
  });
  g.setLineDash([]);
  if (h.length > 1){
    g.strokeStyle = '#378ADD'; g.lineWidth = 2; g.lineJoin = 'round'; g.beginPath();
    h.forEach((v, i) => i ? g.lineTo(X(i), Y(v)) : g.moveTo(X(i), Y(v)));
    g.stroke();
  }
}

function fmtUptime(s){
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), x = s % 60;
  return (h ? h + 'h ' : '') + (m ? m + 'min ' : '') + x + 's';
}

async function atualizar(){
  try{
    const d = await (await fetch('/api/dados')).json();
    ultimo = d;
    $('valor').textContent = d.valor;
    const b = $('estado'); b.textContent = TXT[d.estado]; b.style.background = COR[d.estado];
    if (document.activeElement !== $('baixo')) $('baixo').value = d.baixo;
    if (document.activeElement !== $('medio')) $('medio').value = d.medio;
    if (!urlEditada && document.activeElement !== $('webhookUrl')) $('webhookUrl').value = d.webhookUrl || '';
    desenhar(d.hist, d.baixo, d.medio);

    let w;
    if (!d.webhook) w = 'Webhook não configurado (informe a URL acima e clique em Salvar URL).';
    else if (d.codigoWebhook === 0) w = 'Webhook configurado. Nenhum envio ainda.';
    else if (d.codigoWebhook >= 200 && d.codigoWebhook < 300) w = 'Último envio: OK (HTTP ' + d.codigoWebhook + ')';
    else w = 'Último envio: FALHOU (código ' + d.codigoWebhook + ')';
    $('statusWebhook').textContent = w;
    $('rodape').textContent = 'IP ' + d.ip + (d.ap ? ' (modo ponto de acesso)' : '') + ' · ligado há ' + fmtUptime(d.uptime);
  }catch(e){
    const b = $('estado'); b.textContent = 'sem conexão'; b.style.background = '#888';
  }
}

$('salvar').onclick = async () => {
  const r = await fetch('/api/limites?baixo=' + $('baixo').value + '&medio=' + $('medio').value);
  $('msgLimites').textContent = r.ok ? 'Limites salvos.' : 'Valores inválidos (o de perigo deve ser maior que o de atenção).';
};
$('webhookUrl').oninput = () => { urlEditada = true; };
$('salvarWebhook').onclick = async () => {
  const url = $('webhookUrl').value.trim();
  $('msgWebhook').textContent = 'Salvando URL...';
  try{
    const r = await fetch('/api/webhook', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: 'url=' + encodeURIComponent(url)
    });
    $('msgWebhook').textContent = r.ok
      ? (url ? 'URL do webhook salva no ESP32.' : 'Webhook desativado (URL removida).')
      : 'URL inválida (use http:// ou https://, sem espaços).';
    if (r.ok) { urlEditada = false; atualizar(); }
  }catch(e){ $('msgWebhook').textContent = 'Erro ao salvar URL no ESP32.'; }
};
$('testar').onclick = async () => {
  $('msgWebhook').textContent = 'Enviando...';
  try{
    const d = await (await fetch('/api/teste-webhook')).json();
    if (d.ok) $('msgWebhook').textContent = 'Teste enviado com sucesso (HTTP ' + d.codigo + ').';
    else if (d.codigo === 0) $('msgWebhook').textContent = 'Webhook não configurado. Salve a URL acima antes de testar.';
    else $('msgWebhook').textContent = 'Falha no envio (código ' + d.codigo + '). Confira a URL e se o fluxo do n8n está publicado.';
  }catch(e){ $('msgWebhook').textContent = 'Erro ao falar com o ESP32.'; }
};
window.addEventListener('resize', () => { if (ultimo) desenhar(ultimo.hist, ultimo.baixo, ultimo.medio); });
atualizar(); setInterval(atualizar, 1000);
</script>
</body>
</html>
)rawliteral";

// =====================================================================
//  SENSOR E CLASSIFICAÇÃO
// =====================================================================
int lerSensorMedia() {
  long soma = 0;
  for (int i = 0; i < N_AMOSTRAS; i++) {
    soma += analogRead(MQ2_PIN);
    delay(5);
  }
  return soma / N_AMOSTRAS;
}

// Histerese: para SAIR de um nível, a leitura precisa cair HISTERESE abaixo do limite.
Estado classificar(int v, Estado atual) {
  int baixo = limiteBaixo;
  int medio = limiteMedio;
  if (atual == PERIGO) medio -= HISTERESE;
  if (atual == ATENCAO || atual == PERIGO) baixo -= HISTERESE;
  if (v >= medio) return PERIGO;
  if (v >= baixo) return ATENCAO;
  return SEGURO;
}

void atualizarAlertas() {
  switch (estado) {
    case AQUECENDO:
      digitalWrite(LED_PIN, (millis() / 500) % 2);   // LED pisca no aquecimento
      digitalWrite(BUZZER_PIN, LOW);
      break;
    case SEGURO:
      digitalWrite(LED_PIN, LOW);
      digitalWrite(BUZZER_PIN, LOW);
      break;
    case ATENCAO:
      digitalWrite(LED_PIN, HIGH);
      digitalWrite(BUZZER_PIN, LOW);
      break;
    case PERIGO:
      digitalWrite(LED_PIN, HIGH);
      digitalWrite(BUZZER_PIN, HIGH);
      break;
  }
}

// =====================================================================
//  WEBHOOK (n8n)
// =====================================================================
String ipAtual() {
  return (modoAP ? WiFi.softAPIP() : WiFi.localIP()).toString();
}

String jsonEscape(const String& s) {
  String out;
  out.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else out += c;
  }
  return out;
}

bool enviarWebhook(const char* evento, const String& mensagem) {
  if (webhookUrl.length() == 0) {
    ultimoCodigoWebhook = 0;
    return false;
  }
  if (modoAP || WiFi.status() != WL_CONNECTED) {
    ultimoCodigoWebhook = -1;
    return false;
  }

  String corpo = "{";
  corpo += "\"dispositivo\":\"" + jsonEscape(String(DEVICE_NAME)) + "\"";
  corpo += ",\"evento\":\"" + String(evento) + "\"";
  corpo += ",\"estado\":\"" + String(NOMES[estado]) + "\"";
  corpo += ",\"valor\":" + String(valorAtual);
  corpo += ",\"limite_baixo\":" + String(limiteBaixo);
  corpo += ",\"limite_medio\":" + String(limiteMedio);
  corpo += ",\"ip\":\"" + ipAtual() + "\"";
  corpo += ",\"uptime_s\":" + String(millis() / 1000);
  corpo += ",\"mensagem\":\"" + jsonEscape(mensagem) + "\"";
  corpo += "}";

  String url = webhookUrl;
  WiFiClientSecure seguro;
  WiFiClient simples;
  HTTPClient http;

  if (url.startsWith("https")) {
    seguro.setInsecure();            // não valida o certificado (ok para projeto acadêmico)
    http.begin(seguro, url);
  } else {
    http.begin(simples, url);
  }
  http.setTimeout(4000);
  http.addHeader("Content-Type", "application/json");

  int codigo = http.POST(corpo);
  http.end();

  ultimoCodigoWebhook = codigo;
  Serial.printf("Webhook '%s' -> HTTP %d\n", evento, codigo);
  return codigo >= 200 && codigo < 300;
}

void aoMudarEstado(Estado anterior, Estado novo) {
  Serial.printf("Estado: %s -> %s\n", NOMES[anterior], NOMES[novo]);

  if (novo == PERIGO) {
    enviarWebhook("perigo", "🚨 PERIGO: possível vazamento de gás! Leitura: " + String(valorAtual) +
                            " (limite: " + String(limiteMedio) + ")");
    ultimoEnvioPerigo = millis();
  } else if (novo == ATENCAO && anterior == SEGURO) {
    enviarWebhook("atencao", "⚠️ Atenção: nível de gás elevado. Leitura: " + String(valorAtual));
  } else if (novo == SEGURO) {
    enviarWebhook("normalizado", "✅ Ambiente normalizado. Leitura: " + String(valorAtual));
  }
  // PERIGO -> ATENCAO: sem novo alerta (o ambiente está melhorando, mas ainda não normalizou)
}

// =====================================================================
//  CICLO DE LEITURA
// =====================================================================
void lerEAtualizar() {
  valorAtual = lerSensorMedia();

  // Histórico circular para o gráfico
  hist[histIdx] = valorAtual;
  histIdx = (histIdx + 1) % HIST_N;
  if (histCount < HIST_N) histCount++;

  // Compatível com o script Python
  Serial.print("GAS:");
  Serial.println(valorAtual);

  if (millis() < TEMPO_AQUECIMENTO_MS) {
    estado = AQUECENDO;
    return;
  }
  if (estado == AQUECENDO) estado = SEGURO;   // fim do aquecimento (sem webhook)

  Estado novo = classificar(valorAtual, estado);
  if (novo != estado) {
    Estado anterior = estado;
    estado = novo;
    aoMudarEstado(anterior, novo);
  } else if (estado == PERIGO && millis() - ultimoEnvioPerigo >= REENVIO_PERIGO_MS) {
    enviarWebhook("lembrete", "🚨 Gás ainda em nível de PERIGO. Leitura: " + String(valorAtual));
    ultimoEnvioPerigo = millis();
  }
}

// =====================================================================
//  SERVIDOR WEB
// =====================================================================
void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", PAGINA);
}

void handleDados() {
  String j;
  j.reserve(2400);
  j += "{\"valor\":" + String(valorAtual);
  j += ",\"estado\":\"" + String(NOMES[estado]) + "\"";
  j += ",\"baixo\":" + String(limiteBaixo);
  j += ",\"medio\":" + String(limiteMedio);
  j += ",\"uptime\":" + String(millis() / 1000);
  j += ",\"ip\":\"" + ipAtual() + "\"";
  j += ",\"ap\":" + String(modoAP ? "true" : "false");
  j += ",\"webhook\":" + String(webhookUrl.length() > 0 ? "true" : "false");
  j += ",\"webhookUrl\":\"" + jsonEscape(webhookUrl) + "\"";
  j += ",\"codigoWebhook\":" + String(ultimoCodigoWebhook);
  j += ",\"hist\":[";
  int inicio = (histIdx - histCount + HIST_N) % HIST_N;
  for (int i = 0; i < histCount; i++) {
    if (i) j += ",";
    j += String(hist[(inicio + i) % HIST_N]);
  }
  j += "]}";
  server.send(200, "application/json", j);
}

void handleLimites() {
  if (server.hasArg("baixo") && server.hasArg("medio")) {
    int b = server.arg("baixo").toInt();
    int m = server.arg("medio").toInt();
    if (b > 0 && m > b && m <= 4095) {
      limiteBaixo = b;
      limiteMedio = m;
      prefs.putInt("baixo", b);
      prefs.putInt("medio", m);
      server.send(200, "application/json", "{\"ok\":true}");
      return;
    }
  }
  server.send(400, "application/json", "{\"ok\":false}");
}

void handleWebhook() {
  if (server.hasArg("url")) {
    String u = server.arg("url");
    u.trim();
    bool valida = (u.length() == 0) ||
                  (u.length() <= 250 && u.indexOf(' ') < 0 &&
                   (u.startsWith("http://") || u.startsWith("https://")));
    if (valida) {
      webhookUrl = u;
      prefs.putString("webhook", webhookUrl);
      ultimoCodigoWebhook = 0;
      Serial.print("Webhook URL atualizada: ");
      Serial.println(webhookUrl.length() > 0 ? webhookUrl : "(desativado)");
      server.send(200, "application/json", "{\"ok\":true}");
      return;
    }
  }
  server.send(400, "application/json", "{\"ok\":false}");
}

void handleTesteWebhook() {
  bool ok = enviarWebhook("teste", "🧪 Teste do webhook do detector de gás. Leitura atual: " + String(valorAtual));
  server.send(200, "application/json",
              "{\"ok\":" + String(ok ? "true" : "false") + ",\"codigo\":" + String(ultimoCodigoWebhook) + "}");
}

// =====================================================================
//  REDE
// =====================================================================
void iniciarWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(DEVICE_NAME);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print("Conectando ao Wi-Fi");
  unsigned long ini = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - ini < 15000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    modoAP = false;
    WiFi.setAutoReconnect(true);
    Serial.print("Conectado! Abra no navegador: http://");
    Serial.println(WiFi.localIP());
  } else {
    modoAP = true;
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    Serial.printf("Wi-Fi indisponível. Modo AP: rede '%s' (senha '%s').\n", AP_SSID, AP_PASS);
    Serial.print("Abra no navegador: http://");
    Serial.println(WiFi.softAPIP());
  }

  if (MDNS.begin(DEVICE_NAME)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("Também disponível em: http://%s.local\n", DEVICE_NAME);
  }
}

// =====================================================================
//  SETUP / LOOP
// =====================================================================
void setup() {
  Serial.begin(115200);
  pinMode(MQ2_PIN, INPUT);
  pinMode(LED_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  analogReadResolution(12);          // 0 a 4095
  analogSetAttenuation(ADC_11db);    // faixa até ~3,3 V

  prefs.begin("gas", false);
  limiteBaixo = prefs.getInt("baixo", 800);
  limiteMedio = prefs.getInt("medio", 2000);
  webhookUrl  = prefs.getString("webhook", N8N_WEBHOOK_URL);
  webhookUrl.trim();

  iniciarWiFi();

  server.on("/", handleRoot);
  server.on("/api/dados", handleDados);
  server.on("/api/limites", handleLimites);
  server.on("/api/webhook", handleWebhook);
  server.on("/api/teste-webhook", handleTesteWebhook);
  server.begin();

  Serial.print("Webhook configurado: ");
  Serial.println(webhookUrl.length() > 0 ? webhookUrl : "(nenhum — configure no dashboard)");
  Serial.println("Aquecendo o sensor MQ-2 (20 s)...");
}

void loop() {
  server.handleClient();

  unsigned long agora = millis();
  if (agora - ultimaLeitura >= INTERVALO_MS) {
    ultimaLeitura = agora;
    lerEAtualizar();
  }
  atualizarAlertas();

  // Reconexão automática do Wi-Fi
  if (!modoAP && WiFi.status() != WL_CONNECTED && agora - ultimaTentativaWiFi > 10000) {
    ultimaTentativaWiFi = agora;
    WiFi.reconnect();
  }
}
