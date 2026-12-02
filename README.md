# TermoNodo Autónomo — Sistema Embebido Híbrido de Monitoreo y Actuación Térmica

**TermoNodo Autónomo** es un prototipo de producto embebido desarrollado por **Esteban Becerra Loaiza** bajo una arquitectura distribuida **Host/Gateway + Microcontrolador Dedicado (uC)** para el monitoreo térmico continuo, actuación local determinista y gestión remota vía web sin depender de servicios en la nube.

---

## 1. Descripción General y Arquitectura del Sistema

El sistema divide las responsabilidades críticas de tiempo real y las tareas de conectividad de red en dos unidades de procesamiento especializadas que se comunican mediante un enlace serial **UART (115200 bps, 8N1)** utilizando tramas estructuradas en formato JSON:

* **Nodo Microcontrolador (`Raspberry Pi Pico - RP2040`):** Encargado de la adquisición periódica de temperatura ($1\text{ Hz}$) mediante el sensor térmico interno del RP2040, ejecución del lazo de control con histéresis de $0.3\text{ }^\circ\text{C}$, activación física inmediata del indicador de alerta (LED de estado) e instrumentación interna de memoria y frecuencia de ejecución.
* **Nodo Host / Gateway (`ESP32-S3`):** Actúa como controlador principal y puerta de enlace. Gestiona el almacenamiento persistente en memoria Flash no volátil (**NVS**), el modo de configuración inicial (**Bring-Up** mediante Punto de Acceso Wi-Fi propio), el servidor web HTTP (puerto TCP 80), la resolución de nombres local (**mDNS**), la sincronización bidireccional con el microcontrolador y el restablecimiento de fábrica (**Factory Reset**) tanto por hardware (botón físico `BOOT`) como por interfaz web.

### Diagrama de Bloques de Hardware e Interfaz

```mermaid
flowchart LR
    subgraph Usuario ["Usuario Final (PC / Smartphone)"]
        WEB["Navegador Web\n(HTTP / mDNS)"]
    end

    subgraph HOST ["Host / Gateway: ESP32-S3 (C/C++ FreeRTOS)"]
        WIFI["Interfaz Wi-Fi\n(Modo AP Bring-Up / Modo STA)"]
        SRV["Servidor Web HTTP\n(Puerto TCP 80 + API JSON)"]
        NVS["Memoria Flash NVS\n(SSID, Pass, Umbral)"]
        BTN["Botón Físico BOOT\n(Factory Reset 5s)"]
        MON_ESP["Instrumentación Soft\n(Heap, CPU, Red, UART)"]
    end

    subgraph UC ["Microcontrolador: Raspberry Pi Pico (RP2040)"]
        SENS["Sensor Térmico\nInterno ADC"]
        CTRL["Lazo de Control\n(Histéresis 0.3 °C)"]
        ACT["Actuador Físico\n(LED Integrado + GP15)"]
        MON_PICO["Instrumentación Soft\n(Heap, Loop Hz, UART)"]
    end

    WEB <-->|"Wi-Fi 2.4 GHz\n(TCP/IP - HTTP)"| WIFI
    WIFI <--> SRV
    SRV <--> NVS
    BTN -->|"Polling 5s"| NVS
    SRV <--> MON_ESP

    SRV <-->|"UART 115200 bps\nTX: GPIO17 <-> RX: GP1\nRX: GPIO18 <-> TX: GP0\nGND Común"| CTRL
    SENS --> CTRL
    CTRL --> ACT
    CTRL <--> MON_PICO
```

### Diagrama de Flujo y Máquina de Estados del Sistema

```mermaid
stateDiagram-v2
    [*] --> Arranque: Energizar Sistema (5V USB)
    Arranque --> VerificarNVS: Inicializar UART (115200 bps) y NVS

    VerificarNVS --> ModoBringUp: Sin configuración (cfg = false)
    VerificarNVS --> ModoOperacion: Configuración válida encontrada (cfg = true)

    state ModoBringUp {
        [*] --> CrearAP: Levantar Wi-Fi AP "TermoNodo-Setup"
        CrearAP --> PortalWeb: Servir formulario en 192.168.4.1
        PortalWeb --> GuardarNVS: Usuario envía SSID, Pass y Umbral
        GuardarNVS --> ReinicioSistema: Persistir en Flash y reiniciar
    }

    state ModoOperacion {
        [*] --> ConectarSTA: Conectar a Router Wi-Fi + mDNS (termonodo.local)
        ConectarSTA --> CicloActivo: Sincronizar umbral vía UART con RP2040
        CicloActivo --> CicloActivo: Leer JSON Pico (1 Hz) / Servir Dashboard / Actualizar Umbral
        CicloActivo --> EjecutarReset: Botón BOOT >= 5s o clic en "Factory Reset"
        EjecutarReset --> BorrarNVS: preferences.clear()
    }

    ReinicioSistema --> Arranque
    BorrarNVS --> Arranque
```

### Mapa de Conexiones Físicas (Interfaz Host – uC)

| Pin en ESP32-S3 (Host) | Pin en Raspberry Pi Pico (uC) | Señal / Función | Nivel Lógico |
| :--- | :--- | :--- | :--- |
| **GND** | **GND** (Pin 38) | Referencia de tierra común (obligatoria) | $0\text{ V}$ |
| **GPIO 17** (`UART1 TX`) | **GP1** (`UART0 RX` - Pin 2) | Envío de comandos de umbral (ESP32 hacia Pico) | $3.3\text{ V}$ TTL |
| **GPIO 18** (`UART1 RX`) | **GP0** (`UART0 TX` - Pin 1) | Telemetría JSON de sensores y recursos (Pico hacia ESP32) | $3.3\text{ V}$ TTL |
| **Puerto USB-C** | **Puerto Micro-USB** | Alimentación independiente regulada | $5.0\text{ V}$ DC |

![Montaje físico en protoboard entre ESP32-S3 y Raspberry Pi Pico](evidencias/07_montaje_hardware_uart.jpg)

---

## 2. Análisis de Requerimientos y Justificación Técnica

### Requerimientos Funcionales (RF)
* **RF01 — Puesta en marcha autónoma (Bring-Up):** El equipo debe iniciar sin credenciales precompiladas en el código fuente, desplegando un punto de acceso Wi-Fi propio para que un usuario final configure la red y los parámetros operativos desde un navegador web.
* **RF02 — Persistencia de configuración:** Los parámetros ingresados (SSID, contraseña y umbral térmico) deben almacenarse en memoria no volátil (NVS) y recuperarse automáticamente tras cortes de energía.
* **RF03 — Adquisición y actuación determinista:** El microcontrolador debe muestrear la temperatura cada $1000\text{ ms}$ ($1\text{ Hz}$) y accionar localmente la alerta luminosa cuando se supere el umbral, manteniendo autonomía incluso si se pierde temporalmente la conexión Wi-Fi.
* **RF04 — Interfaz web de monitoreo y control:** El Host debe servir un panel web responsivo que muestre la temperatura en tiempo real, el estado de alerta, el ajuste dinámico del umbral y las métricas de recursos de ambos procesadores.
* **RF05 — Restablecimiento de fábrica (Factory Reset):** El sistema debe permitir borrar toda la configuración almacenada y retornar al estado inicial de fábrica mediante una acción física directa (mantener pulsado el botón `BOOT` durante 5 segundos) o desde la interfaz web.

### Requerimientos No Funcionales (RNF) y Justificación de Arquitectura
* **RNF01 — Entorno Linux, eficiencia energética y viabilidad económica:** Se empleó **Linux como sistema operativo base** para el entorno de ingeniería, compilación, gestión de herramientas y diagnóstico del proyecto. No obstante, para el nodo físico de despliegue se descartó el uso de un computador de placa única (**SBC** dedicado tipo Raspberry Pi 4/5) debido a **restricciones presupuestarias y dificultad de adquisición económica**. Siguiendo criterios estrictos de **eficiencia energética, optimización de costos (BOM), velocidad de arranque y determinismo**, se seleccionó el **ESP32-S3** (ejecutando firmware compilado en C/C++ sobre FreeRTOS) para desempeñar el rol de Host/Gateway junto a la **Raspberry Pi Pico (RP2040)** como nodo sensor/actuador, logrando un sistema autónomo de bajo consumo, arranque en menos de $2\text{ segundos}$ e inmunidad ante corrupción de almacenamiento por cortes de energía.
* **RNF02 — Instrumentación Soft Embebida:** Dado que los microcontroladores *bare-metal*/RTOS operan sin herramientas de escritorio pesadas como `valgrind` o `htop`, se implementó telemetría interna en tiempo real expuesta en el endpoint `/api/telemetry` y en el dashboard web:
  * Monitoreo dinámico de memoria RAM libre (`ESP.getFreeHeap()`, `ESP.getMinFreeHeap()` y `rp2040.getFreeHeap()`).
  * Frecuencia real de reloj de CPU ($240\text{ MHz}$ en ESP32-S3) y frecuencia efectiva del lazo de control en el RP2040 ($\approx 194\,300\text{ Hz}$).
  * Contadores acumulados de tráfico en bytes (RX/TX) tanto en el canal físico UART como en el servidor web HTTP (puerto TCP 80).

---

## 3. Manual de Usuario (Guía para Usuarios Finales)

Este dispositivo está diseñado para ponerse en funcionamiento sin necesidad de instalar programas ni modificar código.

### Paso 1: Encendido del Dispositivo
1. Conecte el cable de alimentación USB al módulo principal (**ESP32-S3**) y el cable auxiliar al módulo sensor (**Raspberry Pi Pico**).
2. Verifique que los indicadores luminosos de ambas placas se enciendan.

### Paso 2: Configuración Inicial (Modo Bring-Up)
Cuando el equipo se enciende por primera vez (o después de un restablecimiento de fábrica), crea su propia red Wi-Fi temporal:
1. Desde su teléfono móvil o computador, abra la configuración de redes Wi-Fi y conéctese a la red llamada **`TermoNodo-Setup`** (no requiere contraseña).
   * *Nota:* Si su teléfono indica que la red no tiene acceso a Internet, seleccione **"Mantener conexión"**.
2. Abra cualquier navegador web (Chrome, Safari, Edge) e ingrese en la barra de direcciones:
   `http://192.168.4.1`
3. Complete los tres campos del formulario en pantalla:
   * **Nombre de Red Wi-Fi (SSID):** Escriba el nombre exacto de su red Wi-Fi doméstica o de oficina (banda $2.4\text{ GHz}$).
   * **Contraseña Wi-Fi:** Ingrese la clave de su red.
   * **Umbral de Alerta Térmica (°C):** Defina la temperatura límite a partir de la cual se activará la alerta (por ejemplo, `28.0`).
4. Presione el botón azul **Guardar e Iniciar Sistema**. El equipo guardará sus datos y se reiniciará automáticamente.

![Portal web de configuración inicial Bring-Up](evidencias/02_portal_bringup.jpg)

### Paso 3: Monitoreo y Control en Operación Normal
1. Vuelva a conectar su teléfono o computador a su red Wi-Fi habitual.
2. Abra el navegador e ingrese la dirección **`http://termonodo.local`** (o la dirección IP local asignada por su router, visible en la consola de diagnóstico).
3. En el panel principal (**TermoNodo Autónomo**) podrá:
   * Visualizar la temperatura actual medida en tiempo real.
   * Identificar el estado del entorno: etiqueta verde (**OPERACIÓN NORMAL**) o etiqueta roja (**ALERTA: UMBRAL SUPERADO**, acompañada del encendido del LED verde en el módulo sensor).
   * Modificar el límite de temperatura en cualquier momento escribiendo el nuevo valor en la casilla **Control de Actuación** y pulsando **Actualizar Umbral**.

| Estado de Alerta Activa | Estado de Operación Normal |
| :---: | :---: |
| ![Dashboard en estado de alerta](evidencias/04_dashboard_alerta.jpg) | ![Dashboard en operación normal](evidencias/05_dashboard_normal.jpg) |

### Paso 4: Restablecimiento de Fábrica (Factory Reset)
Si cambia de router Wi-Fi o desea entregar el equipo a otro usuario:
* **Opción A (Desde la web):** Pulse el botón rojo **Factory Reset (Volver a Bring-Up)** en el panel de control y confirme la acción.
* **Opción B (Botón físico en el equipo):** Mantenga presionado el botón **`BOOT`** del módulo ESP32-S3 durante **5 segundos** continuos hasta que el equipo se reinicie.

Tras el reinicio, el dispositivo borrará las credenciales anteriores y volverá a emitir la red **`TermoNodo-Setup`**.

![Confirmación de Factory Reset](evidencias/06_factory_reset_web.jpg)

---

## 4. Matriz de Verificación y Evidencia de Pruebas

La siguiente matriz documenta las pruebas unitarias y de integración ejecutadas íntegramente por **Esteban Becerra Loaiza** sobre el prototipo físico, especificando las herramientas de inspección, métricas medidas y evidencias gráficas:

| ID | Módulo / Requisito | Descripción de la Prueba | Herramienta de Inspección | Resultado Esperado | Resultado Obtenido (Medido) | Evidencia | Implementado y Probado por |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **PU-01** | Microcontrolador (`RP2040`) | Lectura periódica del sensor térmico y generación de telemetría JSON a $1\text{ Hz}$. | Monitor Serie (`115200 baud`) | Trama JSON válida cada $1000\text{ ms}$ con temperatura y métricas internas. | Trama estable: `temp: 38.84 °C`, `pico_heap: 251624 B`, `pico_hz: 194319 Hz`. | `evidencias/01_prueba_unitaria_pico.jpg` | Esteban Becerra Loaiza |
| **PU-02** | Actuación Local (`RP2040`) | Cambio de umbral por comando serial (`{"thresh":45.0}`) y conmutación de LED. | Monitor Serie + Inspección visual LED | Cambio de estado `alert: 1` a `0` y apagado/encendido del LED físico. | `[CONFIG] Nuevo umbral aplicado: 45.00 C`, `alert: 0`, LED conmuta sin rebotes. | `evidencias/01_prueba_unitaria_pico.jpg` | Esteban Becerra Loaiza |
| **PI-01** | Bring-Up y Persistencia NVS (`ESP32-S3`) | Arranque sin credenciales, despliegue AP `TermoNodo-Setup` y guardado en Flash. | Navegador Web (`192.168.4.1`) + Monitor Serie | Conexión exitosa al router configurado tras reinicio automático. | Conexión exitosa a SSID `Ebl`, IP asignada `10.60.82.190` y mDNS `termonodo.local`. | `evidencias/02_portal_bringup.jpg` `evidencias/03_conexion_wifi_serial.jpg` | Esteban Becerra Loaiza |
| **PI-02** | Enlace UART Híbrido (`ESP32` y `Pico`) | Recepción de telemetría de la Pico y envío bidireccional de umbrales desde la web. | Endpoint `/api/telemetry` + Dashboard Web | Estado `CONECTADO` y actualización de bytes RX/TX sin pérdida de paquetes. | Enlace `CONECTADO`; tráfico verificado: `UART RX: 2330 B / TX: 90 B`. | `evidencias/04_dashboard_alerta.jpg` `evidencias/07_montaje_hardware_uart.jpg` | Esteban Becerra Loaiza |
| **PI-03** | Instrumentación Soft y Red | Verificación de consumo de memoria Heap, CPU y tráfico HTTP TCP 80 en operación. | Telemetría embebida (`ESP.getFreeHeap`) + DevTools | Memoria libre estable sin fugas (*memory leaks*) durante la operación web. | Heap libre ESP32-S3: `240876 B` (mín. `222264 B`), CPU `240 MHz`, TCP `80` activo. | `evidencias/05_dashboard_normal.jpg` | Esteban Becerra Loaiza |
| **PI-04** | Factory Reset | Borrado de partición NVS mediante interfaz web / botón físico `BOOT` (5 s). | Navegador Web + Monitor Serie ESP32-S3 | Eliminación de credenciales y retorno inmediato al modo AP `TermoNodo-Setup`. | Confirmación ejecutada, NVS limpiada y retorno automático al portal de Bring-Up. | `evidencias/06_factory_reset_web.jpg` | Esteban Becerra Loaiza |

---

## 5. Despliegue del Código Fuente (Para Desarrolladores)

Si desea compilar y cargar el firmware desde cero en ambas placas:

1. **Entorno:** Instalar **Arduino IDE 2.x** (sobre Linux o Windows) con los paquetes de tarjetas:
   * `esp32` by Espressif Systems (`ESP32S3 Dev Module`, `USB CDC On Boot: Enabled`, `Flash Mode: QIO 80MHz`).
   * `Raspberry Pi Pico/RP2040` by Earle F. Philhower, III (`Raspberry Pi Pico`).
2. **Dependencias:** Instalar la librería **`ArduinoJson`** (v7.x) desde el Gestor de Bibliotecas.
3. **Carga:**
   * Cargar `firmware/nodo_pico/nodo_pico.ino` en la Raspberry Pi Pico.
   * Cargar `firmware/host_esp32s3/host_esp32s3.ino` en el ESP32-S3.
   * Realizar el cableado UART de 3 hilos (`GND`, `GPIO17-GP1`, `GPIO18-GP0`) indicado en la Sección 1.

---

## 6. Autoría y Desarrollo Individual

Este proyecto fue diseñado, implementado, integrado y validado de manera individual por **Esteban Becerra Loaiza**, abarcando la totalidad del ciclo de desarrollo:

* **Arquitectura y Hardware:** Selección de componentes bajo criterios de eficiencia y presupuesto, diseño de interconexión UART TTL a $3.3\text{ V}$ y aislamiento de alimentación en protoboard.
* **Desarrollo de Firmware:** Programación en C/C++ tanto del nodo sensor/actuador (`Raspberry Pi Pico`) como del nodo Host/Gateway (`ESP32-S3`), incluyendo servidor web HTTP, portal de *Bring-Up* con persistencia NVS, *Factory Reset* e instrumentación *soft*.
* **Verificación y Documentación:** Ejecución integral de pruebas unitarias y de integración, recolección de telemetría empírica, redacción de manuales y estructuración del repositorio.

---

## 7. Declaración de Uso de Inteligencia Artificial

En cumplimiento con los principios de rigor técnico y transparencia académica, se declara el uso de múltiples herramientas de Inteligencia Artificial Generativa como apoyo metodológico y de verificación cruzada durante el desarrollo individual de este proyecto:

* **Herramientas utilizadas:** Gemini (Google) y modelos de lenguaje complementarios para contraste técnico.
* **Metodología y rigor de uso:**
  1. **Verificación cruzada y depuración:** Se utilizaron distintas IA de forma rigurosa para contrastar configuraciones de periféricos, validar la gestión de memoria dinámica (`Heap` y `PROGMEM`) en entornos embebidos y auditar la ausencia de condiciones de bloqueo en la comunicación serial UART.
  2. **Estructuración de software y documentación:** Apoyo en el diseño modular del servidor web en C++, serialización JSON con `ArduinoJson`, generación de diagramas de arquitectura en sintaxis Mermaid y revisión de la matriz de pruebas.
* **Validación empírica y trabajo propio:** Cada fragmento de código y recomendación generada fue sometida a verificación rigurosa por parte de **Esteban Becerra Loaiza**, siendo compilada, depurada y probada físicamente sobre las placas **ESP32-S3** y **Raspberry Pi Pico**. La resolución de problemas reales de hardware (gestión de puertos USB-CDC, aislamiento de diodos en pines `5VIN`/`VBUS`, ajuste de histéresis térmica y captura de evidencias) corresponde exclusivamente al trabajo experimental del autor.