// SMARTBOX - V5: codigos de entrega temporarios pelo painel web e Blynk.
// Placa: NodeMCU 1.0 (ESP-12E Module / ESP8266)
// Teclado: linhas D1,D2,D5,RX; colunas D6,D7,D0.
// LEDs: vermelho D3, verde D4 (LOW acende). Servo: sinal D8.

#define BLYNK_TEMPLATE_ID   "TMPL2uZ0vW4QR"
#define BLYNK_TEMPLATE_NAME "SmartBox"
#include "secrets.h"
#define BLYNK_PRINT Serial

#include <ESP8266WiFi.h>
#include <BlynkSimpleEsp8266.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <time.h>
#include <Keypad.h>
#include <Servo.h>

// Preencha com a rede Wi-Fi que possui acesso a internet.
const char* NOME_REDE = SB_WIFI_SSID;
const char* SENHA_REDE = SB_WIFI_PASSWORD;

// Rede local criada pela caixa (opcional, para consultar o status em 192.168.4.1).
const char* NOME_AP = "SmartBox";
const char* SENHA_AP = "troque-esta-senha"; // minimo de 8 caracteres

const int ANGULO_FECHADO = 118;
const int ANGULO_ABERTO = 40;
const unsigned long TEMPO_AVISO_FECHAR = 5000;
const unsigned long TEMPO_BLOQUEIO = 60000;
const unsigned long ESPERA_WIFI = 25000;
const unsigned long INTERVALO_BLYNK = 10000;
const byte MAX_ERROS = 3;
const byte TAMANHO_MAXIMO = 8;

const byte LED_VERMELHO = D3;
const byte LED_VERDE = D4;
const byte PINO_SERVO = D8;

const byte LINHAS = 4;
const byte COLUNAS = 3;
char teclas[LINHAS][COLUNAS] = {
  {'1', '2', '3'}, {'4', '5', '6'}, {'7', '8', '9'}, {'*', '0', '#'}
};
byte pinosLinhas[LINHAS] = {D1, D2, D5, 3}; // RX/GPIO3 usado pelo teclado
byte pinosColunas[COLUNAS] = {D6, D7, D0};
Keypad teclado = Keypad(makeKeymap(teclas), pinosLinhas, pinosColunas, LINHAS, COLUNAS);

Servo trava;
ESP8266WebServer servidor(80);

enum Estado { FECHADA, SENHA_VALIDADA, ABERTA, FECHANDO, BLOQUEADA };
Estado estado = FECHADA;

// V4: servidor -> ESP. Formato: "123456:epoch;654321:epoch".
// V5: ESP -> servidor. Formato: "A|codigo|epoch" ou "E|codigo|epoch".
const byte MAX_CODIGOS = 10;
struct CodigoEntrega { String cod; unsigned long expira; };
CodigoEntrega codigos[MAX_CODIGOS];
byte qtdCodigos = 0;
String usados[MAX_CODIGOS];
byte proxUsado = 0;
String codigoEmUso = "";

String senhaDigitada = "";
byte erros = 0;
unsigned long inicioEstado = 0;
unsigned long ultimoPisca = 0;
unsigned long ultimaTentativaBlynk = 0;
bool ledLigado = false;
bool wifiConectado = false;
bool blynkConectadoAntes = false;
bool precisaAtualizarBlynk = true;
unsigned long totalEntregas = 0;
unsigned long totalErros = 0;
unsigned long totalBloqueios = 0;

String nomeEstado() {
  switch (estado) {
    case FECHADA: return "FECHADA";
    case SENHA_VALIDADA: return "ABRINDO";
    case ABERTA: return "ABERTA";
    case FECHANDO: return "FECHANDO";
    case BLOQUEADA: return "BLOQUEADA";
  }
  return "?";
}

void ligarVermelho(bool ligar) { digitalWrite(LED_VERMELHO, ligar ? LOW : HIGH); }
void ligarVerde(bool ligar) { digitalWrite(LED_VERDE, ligar ? LOW : HIGH); }

void mudarEstado(Estado novo) {
  estado = novo;
  inicioEstado = millis();
  ultimoPisca = millis();
  ledLigado = false;
  precisaAtualizarBlynk = true;
}

void enviarDadosBlynk() {
  Blynk.virtualWrite(V0, nomeEstado());
  Blynk.virtualWrite(V1, totalEntregas);
  Blynk.virtualWrite(V2, totalErros);
  Blynk.virtualWrite(V3, totalBloqueios);
  precisaAtualizarBlynk = false;
}

bool foiUsado(const String& codigo) {
  for (byte i = 0; i < MAX_CODIGOS; i++) if (usados[i] == codigo) return true;
  return false;
}

// Recebe uma lista inteira nova. Codigos ja usados continuam invalidos ate reiniciar.
BLYNK_WRITE(V4) {
  String lista = param.asString();
  qtdCodigos = 0;
  int ini = 0;
  while (ini < (int)lista.length() && qtdCodigos < MAX_CODIGOS) {
    int fim = lista.indexOf(';', ini);
    if (fim < 0) fim = lista.length();
    String item = lista.substring(ini, fim);
    int separador = item.indexOf(':');
    if (separador > 0) {
      String codigo = item.substring(0, separador);
      if (!foiUsado(codigo)) {
        codigos[qtdCodigos].cod = codigo;
        codigos[qtdCodigos].expira = strtoul(item.substring(separador + 1).c_str(), NULL, 10);
        qtdCodigos++;
      }
    }
    ini = fim + 1;
  }
  Serial.printf("Lista de codigos atualizada: %u ativo(s).\n", qtdCodigos);
}

BLYNK_CONNECTED() {
  precisaAtualizarBlynk = true;
  Blynk.syncVirtual(V4); // recebe os codigos tambem apos reiniciar
}

int validarCodigo(const String& codigo) {
  time_t agora = time(nullptr);
  for (byte i = 0; i < qtdCodigos; i++) {
    if (codigos[i].cod == codigo) {
      if (agora < 100000) return -2; // sem NTP: nao abre por seguranca
      if ((unsigned long)agora > codigos[i].expira) return -3;
      return i;
    }
  }
  return -1;
}

void consumirCodigo(int indice) {
  codigoEmUso = codigos[indice].cod;
  usados[proxUsado] = codigoEmUso;
  proxUsado = (proxUsado + 1) % MAX_CODIGOS;
  for (int i = indice; i < (int)qtdCodigos - 1; i++) codigos[i] = codigos[i + 1];
  qtdCodigos--;
}

void avisarSistema(char tipo) {
  if (!Blynk.connected() || codigoEmUso.length() == 0) return;
  Blynk.virtualWrite(V5, String(tipo) + "|" + codigoEmUso + "|" + String((unsigned long)time(nullptr)));
}

void gerenciarBlynk() {
  if (!wifiConectado) return;
  if (Blynk.connected()) {
    Blynk.run();
    if (!blynkConectadoAntes) {
      blynkConectadoAntes = true;
      Serial.println("Nuvem Blynk CONECTADA!");
    }
    if (precisaAtualizarBlynk) enviarDadosBlynk();
  } else if (millis() - ultimaTentativaBlynk > INTERVALO_BLYNK) {
    blynkConectadoAntes = false;
    ultimaTentativaBlynk = millis();
    Serial.println("Tentando conectar ao Blynk...");
    Blynk.connect(3000);
  }
}

void paginaInicial() {
  String html = "<!doctype html><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<meta http-equiv='refresh' content='3'><title>SMARTBOX</title>";
  html += "<style>body{font-family:Arial;background:#103754;color:white;padding:16px}.card{background:#1B4A6B;padding:16px;border-radius:10px}</style>";
  html += "<h1>SMARTBOX</h1><div class='card'><b>Estado: " + nomeEstado() + "</b><p>Codigos ativos: " + String(qtdCodigos);
  html += "</p><p>Entregas: " + String(totalEntregas) + " | Erros: " + String(totalErros) + " | Bloqueios: " + String(totalBloqueios);
  html += "</p><p>Blynk: " + String(Blynk.connected() ? "conectado" : "desconectado") + "</p></div>";
  servidor.send(200, "text/html; charset=utf-8", html);
}

void paginaStatus() {
  String json = "{\"estado\":\"" + nomeEstado() + "\",\"codigos_ativos\":" + String(qtdCodigos);
  json += ",\"entregas\":" + String(totalEntregas) + ",\"nuvem\":\"" + String(Blynk.connected() ? "conectada" : "desconectada") + "\"}";
  servidor.send(200, "application/json", json);
}

void iniciarPontoDeAcesso() {
  WiFi.softAP(NOME_AP, SENHA_AP);
  Serial.print("Rede local SmartBox: "); Serial.println(NOME_AP);
  Serial.print("Abra: http://"); Serial.println(WiFi.softAPIP());
}

void conectarWiFi() {
  WiFi.mode(WIFI_AP_STA);
  iniciarPontoDeAcesso();
  WiFi.setAutoReconnect(true);
  WiFi.begin(NOME_REDE, SENHA_REDE);
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < ESPERA_WIFI) delay(500);
  wifiConectado = WiFi.status() == WL_CONNECTED;
  if (wifiConectado) {
    Serial.print("Wi-Fi conectado. IP: "); Serial.println(WiFi.localIP());
    configTime(-3 * 3600, 0, "pool.ntp.org", "time.google.com");
    MDNS.begin("smartbox");
    ultimaTentativaBlynk = 0;
  } else Serial.println("Wi-Fi nao conectou; a caixa continua offline.");
}

void verificarWiFi() {
  bool conectado = WiFi.status() == WL_CONNECTED;
  if (conectado && !wifiConectado) {
    wifiConectado = true;
    configTime(-3 * 3600, 0, "pool.ntp.org", "time.google.com");
    MDNS.begin("smartbox");
    ultimaTentativaBlynk = 0;
  }
  if (!conectado) wifiConectado = false;
}

void piscarVermelho3x() {
  for (byte i = 0; i < 3; i++) { ligarVermelho(false); delay(150); ligarVermelho(true); delay(150); }
}

void fecharCaixa() {
  trava.write(ANGULO_FECHADO);
  ligarVerde(false); ligarVermelho(true);
  senhaDigitada = "";
  codigoEmUso = "";
  mudarEstado(FECHADA);
  Serial.println("[FECHADA] Digite o codigo e aperte #.");
}

void abrirCaixa() {
  trava.write(ANGULO_ABERTO);
  ligarVermelho(false); ligarVerde(true);
  mudarEstado(ABERTA);
  Serial.println("[ABERTA] Deposite a encomenda e aperte # para confirmar.");
}

void tratarTecladoFechada(char tecla) {
  if (!tecla) return;
  if (tecla == '*') { senhaDigitada = ""; Serial.println("Digitacao apagada."); return; }
  if (tecla != '#') {
    if (senhaDigitada.length() < TAMANHO_MAXIMO) senhaDigitada += tecla;
    return;
  }
  if (senhaDigitada.length() == 0) return;

  int indice = validarCodigo(senhaDigitada);
  if (indice >= 0) {
    Serial.println(">>> CODIGO VALIDO!");
    consumirCodigo(indice);
    avisarSistema('A');
    erros = 0;
    senhaDigitada = "";
    mudarEstado(SENHA_VALIDADA);
    return;
  }

  if (indice == -3) Serial.println(">>> CODIGO EXPIRADO.");
  else if (indice == -2) Serial.println(">>> Aguarde a sincronizacao da hora pela internet.");
  else Serial.println(">>> CODIGO INVALIDO.");
  senhaDigitada = "";
  erros++; totalErros++;
  piscarVermelho3x();
  if (erros >= MAX_ERROS) {
    totalBloqueios++;
    mudarEstado(BLOQUEADA);
    Serial.println("Teclado bloqueado por 1 minuto.");
  }
}

void setup() {
  Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
  pinMode(LED_VERMELHO, OUTPUT); pinMode(LED_VERDE, OUTPUT);
  ligarVerde(false); ligarVermelho(true);
  trava.attach(PINO_SERVO, 500, 2400);
  trava.write(ANGULO_FECHADO);
  servidor.on("/", paginaInicial);
  servidor.on("/status", paginaStatus);
  servidor.begin();
  Blynk.config(BLYNK_AUTH_TOKEN);
  conectarWiFi();
  fecharCaixa();
}

void loop() {
  verificarWiFi();
  gerenciarBlynk();
  servidor.handleClient();
  if (wifiConectado) MDNS.update();
  char tecla = teclado.getKey();

  switch (estado) {
    case FECHADA: tratarTecladoFechada(tecla); break;
    case SENHA_VALIDADA: abrirCaixa(); break;
    case ABERTA:
      if (tecla == '#') {
        totalEntregas++;
        avisarSistema('E');
        mudarEstado(FECHANDO);
        Serial.println("Entrega confirmada. Fechando em 5 segundos...");
      }
      break;
    case FECHANDO:
      if (millis() - ultimoPisca > 250) { ultimoPisca = millis(); ledLigado = !ledLigado; ligarVerde(ledLigado); }
      if (millis() - inicioEstado >= TEMPO_AVISO_FECHAR) fecharCaixa();
      break;
    case BLOQUEADA:
      if (millis() - ultimoPisca > 500) { ultimoPisca = millis(); ledLigado = !ledLigado; ligarVermelho(ledLigado); }
      if (millis() - inicioEstado >= TEMPO_BLOQUEIO) { erros = 0; fecharCaixa(); }
      break;
  }
  delay(10);
}
