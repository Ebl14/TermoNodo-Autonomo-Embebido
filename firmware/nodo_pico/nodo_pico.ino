#include <Arduino.h>
#include <ArduinoJson.h>

// Pines de hardware
const int PIN_LED_EXTERNO = 15; // Para LED indicador en la caja prototipo
const int PIN_UART_TX = 0;      // GP0 -> Conectar a GPIO 18 del ESP32-S3
const int PIN_UART_RX = 1;      // GP1 -> Conectar a GPIO 17 del ESP32-S3

// Parámetros de operación y control
float umbralTemperatura = 28.0; // Umbral inicial por defecto (°C)
bool estadoAlerta = false;
unsigned long ultimoEnvio = 0;
const unsigned long INTERVALO_MUESTREO_MS = 1000; // 1 Hz

// Variables de instrumentación soft (monitoreo interno del uC)
uint32_t bytesTxUART = 0;
uint32_t bytesRxUART = 0;
uint32_t ciclosLoop = 0;
uint32_t ciclosPorSegundo = 0;

void procesarComandoJSON(const String& mensaje) {
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, mensaje);

  if (error) {
    Serial.print("[ERROR JSON] ");
    Serial.println(error.c_str());
    return;
  }

  // Actualizar umbral si el ESP32-S3 (o el monitor serial) envía uno nuevo
  if (doc["thresh"].is<float>() || doc["thresh"].is<int>()) {
    umbralTemperatura = doc["thresh"].as<float>();
    Serial.print("[CONFIG] Nuevo umbral aplicado: ");
    Serial.print(umbralTemperatura);
    Serial.println(" C");
  }
}

void setup() {
  // USB Serial para depuración y pruebas unitarias en el PC
  Serial.begin(115200);

  // UART1 físico para comunicación con el ESP32-S3
  Serial1.setTX(PIN_UART_TX);
  Serial1.setRX(PIN_UART_RX);
  Serial1.begin(115200);

  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(PIN_LED_EXTERNO, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);
  digitalWrite(PIN_LED_EXTERNO, LOW);

  delay(1000);
  Serial.println("=== NODO MICROCONTROLADOR (RP2040) INICIADO ===");
}

void loop() {
  ciclosLoop++;

  // 1. Escuchar comandos desde el ESP32-S3 (UART1)
  if (Serial1.available()) {
    String rx = Serial1.readStringUntil('\n');
    rx.trim();
    if (rx.length() > 0) {
      bytesRxUART += rx.length();
      procesarComandoJSON(rx);
    }
  }

  // 2. Escuchar comandos desde el PC (para pruebas unitarias por USB)
  if (Serial.available()) {
    String rxUsb = Serial.readStringUntil('\n');
    rxUsb.trim();
    if (rxUsb.length() > 0) {
      procesarComandoJSON(rxUsb);
    }
  }

  // 3. Ciclo periódico de sensado, actuación y telemetría (cada 1 segundo)
  unsigned long ahora = millis();
  if (ahora - ultimoEnvio >= INTERVALO_MUESTREO_MS) {
    ultimoEnvio = ahora;
    ciclosPorSegundo = ciclosLoop;
    ciclosLoop = 0;

    // Lectura física del sensor interno de temperatura del RP2040
    float tempActual = analogReadTemp();

    // Lógica de actuación (histéresis simple de 0.3 °C para evitar parpadeo)
    if (tempActual >= umbralTemperatura) {
      estadoAlerta = true;
      digitalWrite(LED_BUILTIN, HIGH);
      digitalWrite(PIN_LED_EXTERNO, HIGH);
    } else if (tempActual <= (umbralTemperatura - 0.3)) {
      estadoAlerta = false;
      digitalWrite(LED_BUILTIN, LOW);
      digitalWrite(PIN_LED_EXTERNO, LOW);
    }

    // Construir trama JSON con variables físicas + instrumentación soft
    JsonDocument docSalida;
    docSalida["temp"] = round(tempActual * 100.0) / 100.0;
    docSalida["thresh"] = umbralTemperatura;
    docSalida["alert"] = estadoAlerta ? 1 : 0;
    docSalida["pico_heap"] = rp2040.getFreeHeap(); // Memoria RAM libre en bytes
    docSalida["pico_hz"] = ciclosPorSegundo;       // Frecuencia real de ejecución del loop
    docSalida["uart_tx"] = bytesTxUART;
    docSalida["uart_rx"] = bytesRxUART;

    String payload;
    serializeJson(docSalida, payload);

    // Enviar al ESP32-S3 por UART físico y mostrar copia en PC
    Serial1.println(payload);
    bytesTxUART += payload.length() + 2;

    Serial.println(payload);
  }
}