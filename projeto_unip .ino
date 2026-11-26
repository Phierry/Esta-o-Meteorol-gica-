/*
  Estação ambiental - ESP32-C3 Super Mini
  Projeto UNIP

  Sensores (módulos):
    DHT22   - temperatura e umidade
    BMP280  - pressão, temperatura e altitude estimada
    LDR     - saída DIGITAL (D0), claro/escuro ajustado no trimpot
    MQ-135  - qualidade do ar (analógico, via divisor de tensão)

  Arduino IDE:
    Placa: "ESP32 Dev Module"
    Tools > USB CDC On Boot > Enabled    (sem isso o Serial Monitor fica vazio)

  Bibliotecas (Library Manager):
    - DHT sensor library (Adafruit)  + Adafruit Unified Sensor
    - Adafruit BMP280 Library
    - PubSubClient (Nick O'Leary)

  LIGAÇÕES
    LDR     D0  -> GPIO 5        VCC -> 3V3   GND -> GND
    MQ-135  AO  -> 22k -> GPIO 1 -> 18k -> GND
            VCC -> 5V            GND -> GND
    DHT22   DAT -> GPIO 10       VCC -> 3V3   GND -> GND
    BMP280  SDA -> GPIO 6
            SCL -> GPIO 7        VCC -> 3V3   GND -> GND
    Todos os GND em comum.

  ATENÇÃO: o LDR precisa estar em 3V3. Se for alimentado em 5V, a saída D0
  sai em 5V e danifica o GPIO do ESP32-C3.

  TÓPICOS MQTT
    projeto_unip/estacao01/dados    -> JSON com as leituras
    projeto_unip/estacao01/status   -> "online" / "offline" (retido, Last Will)
*/

#include <WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <DHT.h>
#include <Adafruit_BMP280.h>

// =================== CONFIGURAÇÃO ===================

// ---------- Wi-Fi (precisa ser rede de 2,4 GHz) ----------
const char* WIFI_SSID  = "fernando";
const char* WIFI_SENHA = "mesadebar";

// ---------- MQTT ----------
// test.mosquitto.org é um broker PÚBLICO de testes: sem usuário, sem senha,
// sem criptografia. Qualquer pessoa no mundo pode ler e publicar nestes tópicos.
const char*    MQTT_HOST  = "test.mosquitto.org";
const uint16_t MQTT_PORTA = 1883;
const char*    PREFIXO    = "projeto_unip";
const char*    ID_ESTACAO = "estacao01";   // mude se houver mais de uma estação

const unsigned long INTERVALO_MS = 10000;  // envio a cada 10 s (mínimo 2 s pelo DHT22)

// =================== PINOS ===================

#define PINO_LDR_D0  5     // saída digital do módulo LDR
#define PINO_MQ135   1     // ADC1, via divisor 22k/18k
#define PINO_DHT     10
#define PINO_SDA     7
#define PINO_SCL     6

// =================== PARÂMETROS DOS SENSORES ===================

// LDR digital: muitos módulos mandam nível BAIXO quando detectam luz.
// Teste cobrindo o sensor com a mão; se o resultado vier trocado, inverta aqui.
const bool LDR_D0_ESCURO_EM_ALTO = true;

// MQ-135
const float DIVISOR_MQ = (22.0 + 18.0) / 18.0;  // fator do divisor (~2,22)
const float VCC_MQ     = 5.0;                   // alimentação do módulo (V)
const float RL_MQ      = 1.0;                   // resistor de carga em kΩ ("102"=1k, "103"=10k)
float       R0_MQ      = 0.0;                   // 0 = MODO CALIBRAÇÃO; depois cole o R0 sugerido
const unsigned long AQUECIMENTO_MS = 120000;    // 2 min de pré-aquecimento

// Curva de CO2 (biblioteca MQ135 do GeorgK) - os ppm são ESTIMATIVAS
const float PARA = 116.6020682;
const float PARB = 2.769034857;
const float CO2_AR_LIMPO = 420.0;

// =================== OBJETOS ===================

WiFiClient   redeCliente;
PubSubClient mqtt(redeCliente);

DHT dht(PINO_DHT, DHT22);
Adafruit_BMP280 bmp(&Wire);
bool bmpOk = false;

char topicoDados[80];
char topicoStatus[80];
String clientId;

unsigned long ultimaLeitura = 0;
unsigned long ultimaTentativaMqtt = 0;

// =================== AUXILIARES ===================

// Média de várias amostras para reduzir o ruído do ADC
int lerMilivoltsMedia(int pino, int amostras = 16) {
  long soma = 0;
  for (int i = 0; i < amostras; i++) {
    soma += analogReadMilliVolts(pino);
    delay(2);
  }
  return soma / amostras;
}

// Acrescenta "nome":valor ao JSON (ou null quando a leitura falhou)
void addCampo(String& json, const char* nome, float valor, int casas) {
  json += '"'; json += nome; json += "\":";
  if (isnan(valor)) json += "null";
  else              json += String(valor, casas);
  json += ',';
}

void escanearI2C() {
  Serial.println("Escaneando barramento I2C...");
  byte achados = 0;
  for (byte end = 1; end < 127; end++) {
    Wire.beginTransmission(end);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  dispositivo em 0x%02X\n", end);
      achados++;
    }
  }
  if (achados == 0) Serial.println("  nenhum - confira SDA/SCL, VCC e GND");
}

void conectarWiFi() {
  Serial.printf("Conectando ao Wi-Fi \"%s\"", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_SENHA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);   // contorna o problema de antena da Super Mini

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(500);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\nWi-Fi OK | IP %s | RSSI %d dBm\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    Serial.println("\nWi-Fi falhou - continua tentando em segundo plano.");
    Serial.println("Confira: a rede e de 2,4 GHz? o nome e a senha estao certos?");
  }
}

// Reconecta ao broker sem travar o loop (uma tentativa a cada 5 s)
void garantirMqtt() {
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED) return;
  if (millis() - ultimaTentativaMqtt < 5000) return;
  ultimaTentativaMqtt = millis();

  Serial.printf("Conectando ao broker %s:%u ... ", MQTT_HOST, MQTT_PORTA);
  // Last Will: se a estação cair, o próprio broker publica "offline"
  bool ok = mqtt.connect(clientId.c_str(), topicoStatus, 1, true, "offline");
  if (ok) {
    Serial.println("OK");
    mqtt.publish(topicoStatus, "online", true);
  } else {
    // -4 timeout | -2 falha de conexao | -1 desconectado | 5 nao autorizado
    Serial.printf("falhou (estado %d)\n", mqtt.state());
  }
}

// =================== SETUP ===================

void setup() {
  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 3000) {}
  Serial.println("\n=== Projeto UNIP - Estacao ambiental (ESP32-C3) ===");

  analogReadResolution(12);
  pinMode(PINO_LDR_D0, INPUT);
  dht.begin();

  Wire.begin(PINO_SDA, PINO_SCL);
  bmpOk = bmp.begin(0x76) || bmp.begin(0x77);
  if (bmpOk) {
    Serial.println("BMP280 OK");
  } else {
    Serial.println("BMP280 NAO encontrado.");
    escanearI2C();
  }

  snprintf(topicoDados,  sizeof(topicoDados),  "%s/%s/dados",  PREFIXO, ID_ESTACAO);
  snprintf(topicoStatus, sizeof(topicoStatus), "%s/%s/status", PREFIXO, ID_ESTACAO);
  clientId = String("c3-") + ID_ESTACAO + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);

  Serial.printf("Topico de dados : %s\n", topicoDados);
  Serial.printf("Topico de status: %s\n", topicoStatus);

  if (R0_MQ == 0) {
    Serial.println("MQ-135 em MODO CALIBRACAO: deixe em ar limpo e anote o R0 sugerido.");
  }
  Serial.printf("MQ-135 aquecendo por %lu s...\n", AQUECIMENTO_MS / 1000);

  mqtt.setServer(MQTT_HOST, MQTT_PORTA);
  mqtt.setBufferSize(512);   // o padrão (256 bytes) é apertado para o JSON
  mqtt.setKeepAlive(30);

  conectarWiFi();
}

// =================== LOOP ===================

void loop() {
  garantirMqtt();
  if (mqtt.connected()) mqtt.loop();

  if (millis() - ultimaLeitura < INTERVALO_MS) return;
  ultimaLeitura = millis();

  // ----- DHT22 -----
  float umidade = dht.readHumidity();
  float tempDht = dht.readTemperature();

  // ----- BMP280 -----
  float tempBmp = NAN, pressao = NAN, altitude = NAN;
  if (bmpOk) {
    tempBmp  = bmp.readTemperature();
    pressao  = bmp.readPressure() / 100.0;     // Pa -> hPa
    altitude = bmp.readAltitude(1013.25);      // estimativa
  }

  // ----- LDR digital -----
  int nivelD0 = digitalRead(PINO_LDR_D0);
  bool escuro = LDR_D0_ESCURO_EM_ALTO ? (nivelD0 == HIGH) : (nivelD0 == LOW);

  // ----- MQ-135 -----
  int mvMq = lerMilivoltsMedia(PINO_MQ135);
  float vModulo = (mvMq / 1000.0) * DIVISOR_MQ;   // tensão real na saída AO
  float rs = NAN, ppm = NAN, r0Sugerido = NAN;
  bool aquecendo = millis() < AQUECIMENTO_MS;

  if (vModulo > 0.05 && vModulo < VCC_MQ) {
    rs = RL_MQ * (VCC_MQ - vModulo) / vModulo;    // resistência do sensor (kΩ)
  }
  if (!aquecendo && !isnan(rs)) {
    if (R0_MQ == 0) r0Sugerido = rs * pow(CO2_AR_LIMPO / PARA, 1.0 / PARB);
    else            ppm = PARA * pow(rs / R0_MQ, -PARB);
  }

  // ----- Monta o JSON -----
  String json = "{";
  addCampo(json, "temp_dht",       tempDht,    1);
  addCampo(json, "umidade",        umidade,    1);
  addCampo(json, "temp_bmp",       tempBmp,    1);
  addCampo(json, "pressao_hpa",    pressao,    1);
  addCampo(json, "altitude_m",     altitude,   0);
  addCampo(json, "mq_mv",          mvMq,       0);
  addCampo(json, "mq_rs_kohm",     rs,         2);
  addCampo(json, "mq_ppm",         ppm,        0);
  addCampo(json, "mq_r0_sugerido", r0Sugerido, 2);
  json += "\"ldr_escuro\":";   json += escuro    ? "true" : "false"; json += ',';
  json += "\"mq_aquecendo\":"; json += aquecendo ? "true" : "false"; json += ',';
  json += "\"rssi\":";         json += WiFi.RSSI();                  json += ',';
  json += "\"uptime_s\":";     json += millis() / 1000;
  json += "}";

  // ----- Mostra no Serial Monitor -----
  Serial.println("----------------------------------------");
  if (isnan(umidade) || isnan(tempDht)) {
    Serial.println("DHT22  : falha na leitura (confira DATA no GPIO 10)");
  } else {
    Serial.printf("DHT22  : %.1f C | %.1f %% UR\n", tempDht, umidade);
  }
  if (bmpOk) Serial.printf("BMP280 : %.1f C | %.1f hPa | ~%.0f m\n", tempBmp, pressao, altitude);
  else       Serial.println("BMP280 : indisponivel");

  Serial.printf("LDR    : D0 = %d -> %s\n", nivelD0, escuro ? "ESCURO" : "CLARO");

  Serial.printf("MQ-135 : %d mV no pino | %.2f V no modulo%s\n", mvMq, vModulo,
                mvMq >= 2450 ? " (saturado - revise o divisor)" : "");
  if (aquecendo) {
    Serial.printf("         aquecendo... faltam %lu s\n", (AQUECIMENTO_MS - millis()) / 1000);
  } else if (isnan(rs)) {
    Serial.println("         sem sinal valido - confira AO, divisor e os 5V");
  } else if (R0_MQ == 0) {
    Serial.printf("         Rs = %.2f kOhm | R0 sugerido = %.2f (em ar limpo)\n", rs, r0Sugerido);
  } else {
    Serial.printf("         Rs/R0 = %.2f | ~%.0f ppm CO2 eq. (estimativa)\n", rs / R0_MQ, ppm);
  }

  // ----- Publica -----
  Serial.println(json);
  if (mqtt.connected()) {
    Serial.println(mqtt.publish(topicoDados, json.c_str())
                   ? "  -> publicado" : "  -> ERRO ao publicar");
  } else {
    Serial.println("  -> sem conexao com o broker, leitura nao enviada");
  }
}
