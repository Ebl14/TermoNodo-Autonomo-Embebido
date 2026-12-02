#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

// Pines de hardware del ESP32-S3
const int PIN_BOOT_BTN = 0;   // Botón físico BOOT para Factory Reset (5 s)
const int PIN_UART_RX  = 18;  // GPIO 18 -> Conectar a GP0 (TX) de la Pico
const int PIN_UART_TX  = 17;  // GPIO 17 -> Conectar a GP1 (RX) de la Pico

WebServer server(80);
Preferences preferences;

// Variables de estado y configuración (NVS)
bool modoBringUp = true;
String wifiSSID = "";
String wifiPass = "";
float umbralTemp = 28.0;

// Datos recibidos desde la Raspberry Pi Pico (uC)
float tempActual = 0.0;
int estadoAlerta = 0;
uint32_t picoHeap = 0;
uint32_t picoHz = 0;
uint32_t picoUartTx = 0;
uint32_t picoUartRx = 0;
unsigned long ultimaRecepcionPico = 0;

// Instrumentación soft del ESP32-S3 (SBC)
uint32_t espUartRxBytes = 0;
uint32_t espUartTxBytes = 0;
uint32_t netRxBytes = 0;
uint32_t netTxBytes = 0;
unsigned long tiempoBotonPresionado = 0;
unsigned long ultimoSyncUmbral = 0;

// --- PÁGINA WEB DE BRING-UP (CONFIGURACIÓN INICIAL) ---
const char HTML_BRINGUP[] PROGMEM = R"=====(
<!DOCTYPE html>
<html lang="es">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>Bring-Up | TermoNodo</title>
  <style>
    body { font-family: system-ui, sans-serif; background: #0f172a; color: #f8fafc; display: flex; justify-content: center; align-items: center; min-height: 100vh; margin: 0; }
    .card { background: #1e293b; padding: 2rem; border-radius: 12px; width: 90%; max-width: 400px; box-shadow: 0 10px 25px rgba(0,0,0,0.4); }
    h2 { margin-top: 0; color: #38bdf8; }
    p { font-size: 0.9rem; color: #94a3b8; }
    label { display: block; margin-top: 1rem; font-size: 0.85rem; color: #cbd5e1; }
    input { width: 100%; padding: 0.6rem; margin-top: 0.3rem; border-radius: 6px; border: 1px solid #334155; background: #0f172a; color: #fff; box-sizing: border-box; }
    button { width: 100%; padding: 0.8rem; margin-top: 1.5rem; background: #0284c7; color: white; border: none; border-radius: 6px; font-weight: bold; cursor: pointer; }
    button:hover { background: #0369a1; }
  </style>
</head>
<body>
  <div class="card">
    <h2>Configuración Inicial (Bring-Up)</h2>
    <p>Asistente de puesta en marcha del sistema autónomo de monitoreo térmico.</p>
    <form action="/save" method="POST">
      <label>Nombre de Red Wi-Fi (SSID):</label>
      <input type="text" name="ssid" required placeholder="Ej: MiWiFi_Casa">
      <label>Contraseña Wi-Fi:</label>
      <input type="password" name="pass" placeholder="Contraseña de la red">
      <label>Umbral de Alerta Térmica (°C):</label>
      <input type="number" step="0.1" name="thresh" value="28.0" required>
      <button type="submit">Guardar e Iniciar Sistema</button>
    </form>
  </div>
</body>
</html>
)=====";

// --- PÁGINA WEB DEL DASHBOARD DE OPERACIÓN E INSTRUMENTACIÓN ---
const char HTML_DASHBOARD[] PROGMEM = R"=====(
<!DOCTYPE html>
<html lang="es">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>TermoNodo | Panel de Control</title>
  <style>
    body { font-family: system-ui, sans-serif; background: #0f172a; color: #f8fafc; margin: 0; padding: 1.5rem; }
    .container { max-width: 850px; margin: auto; }
    h1 { color: #38bdf8; margin-bottom: 0.2rem; }
    .sub { color: #94a3b8; font-size: 0.9rem; margin-bottom: 1.5rem; }
    .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(250px, 1fr)); gap: 1rem; margin-bottom: 1rem; }
    .card { background: #1e293b; padding: 1.2rem; border-radius: 10px; border: 1px solid #334155; }
    .temp-val { font-size: 2.8rem; font-weight: bold; color: #f8fafc; margin: 0.5rem 0; }
    .badge { display: inline-block; padding: 0.35rem 0.8rem; border-radius: 20px; font-weight: bold; font-size: 0.85rem; }
    .ok { background: #065f46; color: #34d399; }
    .alert { background: #7f1d1d; color: #f87171; }
    .row { display: flex; justify-content: space-between; padding: 0.35rem 0; border-bottom: 1px solid #334155; font-size: 0.85rem; }
    .row:last-child { border-bottom: none; }
    input { padding: 0.5rem; border-radius: 6px; border: 1px solid #475569; background: #0f172a; color: white; width: 90px; }
    button { padding: 0.5rem 1rem; border-radius: 6px; border: none; background: #0284c7; color: white; font-weight: bold; cursor: pointer; }
    .btn-danger { background: #b91c1c; margin-top: 1rem; width: 100%; }
  </style>
</head>
<body>
  <div class="container">
    <h1>TermoNodo Autónomo</h1>
    <div class="sub">Arquitectura Híbrida: ESP32-S3 (Host/SBC) + RP2040 Pico (uC Sensor)</div>

    <div class="grid">
      <div class="card">
        <div>Temperatura Actual (RP2040)</div>
        <div class="temp-val"><span id="temp">--</span> °C</div>
        <span id="statusBadge" class="badge ok">ESPERANDO DATOS</span>
      </div>

      <div class="card">
        <div>Control de Actuación</div>
        <p style="font-size:0.85rem; color:#94a3b8;">Umbral activo: <strong id="curThresh">--</strong> °C</p>
        <input type="number" step="0.1" id="newThresh" value="28.0">
        <button onclick="setThresh()">Actualizar Umbral</button>
        <button class="btn-danger" onclick="factoryReset()">Factory Reset (Volver a Bring-Up)</button>
      </div>
    </div>

    <div class="grid">
      <div class="card">
        <h3 style="margin-top:0; color:#38bdf8;">Instrumentación Soft: ESP32-S3</h3>
        <div class="row"><span>RAM Libre (Heap):</span><strong id="espHeap">--</strong></div>
        <div class="row"><span>RAM Mínima Histórica:</span><strong id="espMinHeap">--</strong></div>
        <div class="row"><span>Frecuencia CPU:</span><strong id="espCpu">--</strong></div>
        <div class="row"><span>Tiempo Activo (Uptime):</span><strong id="uptime">--</strong></div>
        <div class="row"><span>Puerto HTTP Activo:</span><strong>TCP 80</strong></div>
        <div class="row"><span>Tráfico Red (RX / TX):</span><strong id="netBytes">--</strong></div>
        <div class="row"><span>Canal UART (RX / TX):</span><strong id="espUart">--</strong></div>
      </div>

      <div class="card">
        <h3 style="margin-top:0; color:#34d399;">Instrumentación Soft: RP2040 Pico</h3>
        <div class="row"><span>Enlace UART uC:</span><strong id="picoLink">--</strong></div>
        <div class="row"><span>RAM Libre Pico (Heap):</span><strong id="picoHeap">--</strong></div>
        <div class="row"><span>Frecuencia Bucle Control:</span><strong id="picoHz">--</strong></div>
        <div class="row"><span>Bytes UART Pico (TX / RX):</span><strong id="picoUart">--</strong></div>
      </div>
    </div>
  </div>

  <script>
    async function fetchTelemetry() {
      try {
        const res = await fetch('/api/telemetry');
        const d = await res.json();
        document.getElementById('temp').innerText = d.temp.toFixed(2);
        document.getElementById('curThresh').innerText = d.thresh.toFixed(1);

        const badge = document.getElementById('statusBadge');
        if (d.alert === 1) {
          badge.className = 'badge alert';
          badge.innerText = 'ALERTA: UMBRAL SUPERADO';
        } else {
          badge.className = 'badge ok';
          badge.innerText = 'OPERACIÓN NORMAL';
        }

        document.getElementById('espHeap').innerText = d.esp_heap + ' B';
        document.getElementById('espMinHeap').innerText = d.esp_min_heap + ' B';
        document.getElementById('espCpu').innerText = d.esp_cpu + ' MHz';
        document.getElementById('uptime').innerText = d.uptime + ' s';
        document.getElementById('netBytes').innerText = d.net_rx + ' B / ' + d.net_tx + ' B';
        document.getElementById('espUart').innerText = d.esp_uart_rx + ' B / ' + d.esp_uart_tx + ' B';

        document.getElementById('picoLink').innerText = d.pico_online ? 'CONECTADO' : 'SIN SEÑAL';
        document.getElementById('picoHeap').innerText = d.pico_heap + ' B';
        document.getElementById('picoHz').innerText = d.pico_hz + ' Hz';
        document.getElementById('picoUart').innerText = d.pico_uart_tx + ' B / ' + d.pico_uart_rx + ' B';
      } catch (e) { console.error(e); }
    }

    async function setThresh() {
      const val = document.getElementById('newThresh').value;
      await fetch('/api/config?thresh=' + encodeURIComponent(val));
      fetchTelemetry();
    }

    async function factoryReset() {
      if (confirm('¿Seguro que deseas borrar la configuración y volver al Bring-Up?')) {
        await fetch('/api/reset');
        alert('Reiniciando dispositivo en modo Bring-Up (Red: TermoNodo-Setup)...');
      }
    }

    setInterval(fetchTelemetry, 1000);
    fetchTelemetry();
  </script>
</body>
</html>
)=====";

void enviarUmbralAPico(float nuevoUmbral) {
  JsonDocument doc;
  doc["thresh"] = nuevoUmbral;
  String out;
  serializeJson(doc, out);
  Serial1.println(out);
  espUartTxBytes += out.length() + 2;
}

void ejecutarFactoryReset() {
  Serial.println("\n[FACTORY RESET] Borrando NVS y retornando a Bring-Up...");
  preferences.begin("termonodo", false);
  preferences.clear();
  preferences.end();
  delay(500);
  ESP.restart();
}

void procesarTramaPico(const String& linea) {
  JsonDocument doc;
  if (deserializeJson(doc, linea)) return;

  if (doc["temp"].is<float>())      tempActual = doc["temp"].as<float>();
  if (doc["alert"].is<int>())       estadoAlerta = doc["alert"].as<int>();
  if (doc["pico_heap"].is<uint32_t>()) picoHeap = doc["pico_heap"].as<uint32_t>();
  if (doc["pico_hz"].is<uint32_t>())   picoHz = doc["pico_hz"].as<uint32_t>();
  if (doc["uart_tx"].is<uint32_t>())   picoUartTx = doc["uart_tx"].as<uint32_t>();
  if (doc["uart_rx"].is<uint32_t>())   picoUartRx = doc["uart_rx"].as<uint32_t>();

  ultimaRecepcionPico = millis();
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BOOT_BTN, INPUT_PULLUP);

  // UART1 físico hacia Raspberry Pi Pico
  Serial1.begin(115200, SERIAL_8N1, PIN_UART_RX, PIN_UART_TX);

  delay(1000);
  Serial.println("\n=== INICIANDO HOST ESP32-S3 (TERMONODO) ===");

  // Leer configuración guardada en memoria Flash (NVS)
  preferences.begin("termonodo", false);
  bool configurado = preferences.getBool("cfg", false);
  if (configurado) {
    wifiSSID = preferences.getString("ssid", "");
    wifiPass = preferences.getString("pass", "");
    umbralTemp = preferences.getFloat("thresh", 28.0);
    modoBringUp = false;
  }
  preferences.end();

  if (modoBringUp) {
    // --- MODO 1: BRING-UP (PUNTO DE ACCESO) ---
    Serial.println("[ESTADO] Dispositivo sin configurar -> Iniciando modo BRING-UP");
    WiFi.mode(WIFI_AP);
    WiFi.softAP("TermoNodo-Setup");
    Serial.print("[BRING-UP] Conéctate al Wi-Fi 'TermoNodo-Setup' y abre: http://");
    Serial.println(WiFi.softAPIP());

    server.on("/", HTTP_GET, []() {
      netTxBytes += sizeof(HTML_BRINGUP);
      server.send_P(200, "text/html", HTML_BRINGUP);
    });

    server.on("/save", HTTP_POST, []() {
      netRxBytes += server.arg("ssid").length() + server.arg("pass").length() + 10;
      String s = server.arg("ssid");
      String p = server.arg("pass");
      float t = server.arg("thresh").toFloat();
      if (t <= 0) t = 28.0;

      preferences.begin("termonodo", false);
      preferences.putBool("cfg", true);
      preferences.putString("ssid", s);
      preferences.putString("pass", p);
      preferences.putFloat("thresh", t);
      preferences.end();

      String resp = "<html><body style='font-family:sans-serif;background:#0f172a;color:#fff;text-align:center;padding-top:50px;'>"
                    "<h2>Configuración Guardada</h2><p>Reiniciando en modo operación...</p></body></html>";
      netTxBytes += resp.length();
      server.send(200, "text/html", resp);
      delay(1500);
      ESP.restart();
    });

    server.begin();
  } else {
    // --- MODO 2: OPERACIÓN NORMAL (ESTACIÓN WI-FI) ---
    Serial.print("[ESTADO] Conectando a red Wi-Fi: ");
    Serial.println(wifiSSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(wifiSSID.c_str(), wifiPass.c_str());

    unsigned long inicioWifi = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - inicioWifi < 20000)) {
      delay(500);
      Serial.print(".");
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.print("\n[RED] Conectado. Abre en tu navegador: http://");
      Serial.println(WiFi.localIP());
      if (MDNS.begin("termonodo")) {
        Serial.println("[RED] También disponible en: http://termonodo.local");
      }
    } else {
      Serial.println("\n[ALERTA RED] No se pudo conectar al Wi-Fi. Mantén BOOT 5s para Factory Reset.");
    }

    // Rutas del servidor web de operación
    server.on("/", HTTP_GET, []() {
      netTxBytes += sizeof(HTML_DASHBOARD);
      server.send_P(200, "text/html", HTML_DASHBOARD);
    });

    server.on("/api/telemetry", HTTP_GET, []() {
      netRxBytes += 35;
      JsonDocument doc;
      doc["temp"] = tempActual;
      doc["thresh"] = umbralTemp;
      doc["alert"] = estadoAlerta;
      doc["esp_heap"] = ESP.getFreeHeap();
      doc["esp_min_heap"] = ESP.getMinFreeHeap();
      doc["esp_cpu"] = ESP.getCpuFreqMHz();
      doc["uptime"] = millis() / 1000;
      doc["net_rx"] = netRxBytes;
      doc["net_tx"] = netTxBytes;
      doc["esp_uart_rx"] = espUartRxBytes;
      doc["esp_uart_tx"] = espUartTxBytes;
      doc["pico_online"] = (millis() - ultimaRecepcionPico < 3000);
      doc["pico_heap"] = picoHeap;
      doc["pico_hz"] = picoHz;
      doc["pico_uart_tx"] = picoUartTx;
      doc["pico_uart_rx"] = picoUartRx;

      String json;
      serializeJson(doc, json);
      netTxBytes += json.length();
      server.send(200, "application/json", json);
    });

    server.on("/api/config", HTTP_GET, []() {
      if (server.hasArg("thresh")) {
        netRxBytes += 20;
        umbralTemp = server.arg("thresh").toFloat();
        preferences.begin("termonodo", false);
        preferences.putFloat("thresh", umbralTemp);
        preferences.end();
        enviarUmbralAPico(umbralTemp);
      }
      server.send(200, "text/plain", "OK");
    });

    server.on("/api/reset", HTTP_GET, []() {
      server.send(200, "text/plain", "RESETTING");
      delay(300);
      ejecutarFactoryReset();
    });

    server.begin();
    enviarUmbralAPico(umbralTemp);
  }
}

void loop() {
  server.handleClient();

  // 1. Verificar botón físico BOOT (GPIO 0) durante 5 segundos para Factory Reset
  if (digitalRead(PIN_BOOT_BTN) == LOW) {
    if (tiempoBotonPresionado == 0) {
      tiempoBotonPresionado = millis();
    } else if (millis() - tiempoBotonPresionado >= 5000) {
      ejecutarFactoryReset();
    }
  } else {
    tiempoBotonPresionado = 0;
  }

  // 2. Leer tramas UART provenientes de la Raspberry Pi Pico
  if (Serial1.available()) {
    String linea = Serial1.readStringUntil('\n');
    linea.trim();
    if (linea.length() > 0) {
      espUartRxBytes += linea.length() + 2;
      procesarTramaPico(linea);
    }
  }

  // 3. Re-sincronizar umbral con la Pico cada 5 segundos (por si la Pico se reinicia)
  if (!modoBringUp && (millis() - ultimoSyncUmbral >= 5000)) {
    ultimoSyncUmbral = millis();
    enviarUmbralAPico(umbralTemp);
  }
}