<p align="center">
  <img src="assets/logo.svg" alt="Sun Tracker ESP32 Banner" width="760">
</p>

# ☀️ Sun Tracker ESP32 — Controlador de Seguidor Solar de 2 Ejes
> **Sistema Embebido de Control PI en Tiempo Real y Alta Confiabilidad para Seguimiento Solar Fotovoltaico en Azimut y Elevación**

> **Controlador determinístico en C++17 sobre SoC ESP32 con lazo cerrado PI dual-axis, compensación anti-windup, supervisión multinivel por FSM y arquitectura de hardware KiCad para la cátedra de Técnicas Digitales 2 (FIE).**

---

## 📖 Descripción Académica / Técnica

El proyecto **Sun Tracker ESP32** constituye la modernización integral y migración de arquitectura del sistema de posicionamiento solar fotovoltaico de dos grados de libertad (**Azimut** horizontal y **Elevación** vertical), originalmente fundamentado en el informe de investigación *UNDEFI 263* sobre microcontroladores AVR (**ATmega168/328**).

El problema crítico que resuelve este sistema es la maximización del rendimiento fotovoltaico instantáneo mediante el apuntamiento ortogonal permanente respecto al vector solar incidente. En lugar de depender de efemérides astronómicas a lazo abierto (que ignoran deformaciones mecánicas o desviaciones de nivelación), el controlador implementa un **seguimiento heliotrópico diferencial a lazo cerrado**:

1. **Captación Óptica Diferencial:** Una pirámide / cruz discriminadora de sombra proyecta penumbra diferencial sobre un arreglo de 4 celdas fotorresistivas (LDR $F_0, F_1, F_2, F_3$).
2. **Procesamiento de Señal Calibrado:** Digitalización de 12 bits en **ADC1** con referencia de tensión grabada en eFuse de fábrica (`analogReadMilliVolts()`), filtrado digital por media móvil y normalización a 10 bits.
3. **Control Cinemático PI Desacoplado:** Cálculo de errores cartesianos normalizados e integración anti-windup independiente por eje, eliminando histéresis y oscilaciones por ruido mediante zona muerta.
4. **Modulación LEDC & Seguridad:** Generación PWM por periférico hardware a 1 kHz (10 bits) acoplado a un puente H dual (**L298N**) con interbloqueos temporales de seguridad (*dead-time*) para prevenir picos inductivos de corriente.

---

> ℹ️ **Estado del Entorno y Calidad de Firmware:**  
> Firmware implementado en **C++17** sobre framework Arduino/PlatformIO (`platform = espressif32@6.13.0`, Arduino Core 2.0.17 fijado). Compilación limpia ejecutada con directivas estrictas de verificación estática de código: `-Wall -Wextra -Werror` (0 advertencias). Cobertura de seguridad verificada mediante Watchdog de hardware (`Loop WDT`), emulación de fallas y telemetría de latencia determinística. Actualmente en fase de puesta en marcha en banco de pruebas físico.

---

## 🚀 Matriz de Características & Estado de Implementación

| Feature / Módulo | Descripción Técnica | Estado |
|---|---|:---:|
| **Lazo PI Desacoplado (Az/El)** | Algoritmo discreto $u[k] = K_p \cdot e[k] + K_i \cdot I[k]$ a $T_s = 20\text{ ms}$ ($50\text{ Hz}$). Conserva calibración validada en informe UNDEFI 263 ($K_p=5.0, K_i=0.1$). | ✅ |
| **Clamping Anti-Windup** | Limitación dinámica del integrador a $\pm 400$ cuentas ($I_{sat} = \pm Reset_{aw}$), impidiendo la saturación por sombras transitorias. | ✅ |
| **Banda Muerta (Dead-Band)** | Umbral de histéresis $|e| \le 5.0$ cuentas ADC. Anula el consumo en reposo y evita vibración/caza (*hunting*) del actuador. | ✅ |
| **Front-End ADC1 Calibrado** | Sensado mediante ADC1 exclusivo (GPIO 36, 39, 34, 35). Lectura en mV compensada por eFuse interno, 8 muestras por canal y resolución reescalada. | ✅ |
| **Generador LEDC PWM (10-bit)** | Modulador PWM por hardware ESP32 a 1 kHz y 1024 niveles de resolución de ciclo de trabajo en ENA (GPIO 25) y ENB (GPIO 26). | ✅ |
| **FSM de Supervisión Multinivel** | Máquina de estados con confirmación temporal: `TRACKING` (operación activa), `NIGHT` (reposo nocturno $<40$ cuentas por 10 s), `SENSOR_FAULT` (detección de línea abierta/desconexión $<10$ cuentas en 200 ms). | ✅ |
| **Dead-Time de Inversión** | Interbloqueo por software de $40\text{ ms}$ con PWM puesto a cero antes de invertir la señal de dirección (`DIR_AZ`/`DIR_EL`), salvaguardando el puente H L298N contra shoot-through o transitorios inductivos. | ✅ |
| **Planificador Determinístico** | Bucle no bloqueante basado en `millis()` con compensación de jitter acumulativo (`lastTick += Ts`) y telemetría de overruns. | ✅ |
| **Watchdog de Hardware (WDT)** | Integración de `enableLoopWDT()` para rearmar el sistema en caso de bloqueo, garantizando arranque seguro con motores en reposo. | ✅ |
| **Telemetría Serial en Vivo** | Transmisión asíncrona a 115200 baudios (buffer TX expandido a 1024 B) emitiendo estado, 4 canales de luz, errores, integradores y PWM cada 500 ms. | ✅ |
| **Diseño Electrónico en KiCad** | Placa de circuito impreso y esquemático completo adaptado a zócalo de ESP32 DevKit V1 de 30 pines, puente H L298N y protecciones. | ✅ |
| **Finales de Carrera (Limit Switches)** | Lógica de tope físico reversible por hardware (contactos NC con pull-up) integrada y configurable mediante directiva `#define USE_LIMIT_SWITCHES`. | 🟡 *(Opcional)* |

---

## 🏛️ Arquitectura del Sistema

<p align="center">
  <img src="assets/architecture.svg" alt="Diagrama de Arquitectura por Capas" width="960">
</p>

### Diagrama de Flujo Funcional Determinístico (ASCII)

```
  [ INICIO: Boot ESP32 ]
            │
            ▼
  [ 1. Init HAL & Salidas de Potencia: Motores en 0V, LEDC 1kHz, Serial 115200, eFuse ADC1 ]
            │
            ▼
  ┌────────────────── BUCLE DETERMINÍSTICO (Ts = 20 ms / 50 Hz) ──────────────────┐
  │                                                                               │
  │  1. Verificación Temporal: Δt ≥ Ts ? (Resincroniza y monitorea Overruns)      │
  │  2. Muestreo ADC1: Lectura analógica eFuse de 4 LDRs (8 muestras promediadas) │
  │  3. Cálculo de Parámetros: Promedio de iluminación global y mínimo canal     │
  │  4. Máquina de Estados de Seguridad (FSM Supervisor):                         │
  │     ├─ Si avg < 40 por > 10 s        ──► Estado = NIGHT (Motores STOP)        │
  │     ├─ Si minF < 10 & avg ≥ 40 (>200ms) ─► Estado = SENSOR_FAULT (STOP)       │
  │     └─ Si avg > 80 / minF ≥ 10       ──► Estado = TRACKING (Lazo Activo)      │
  │                                                                               │
  │  5. Evaluación de Control (si Estado == TRACKING):                            │
  │     ├─ Error Elevación : e_El = [(F2 + F3) - (F0 + F1)] / 2                   │
  │     └─ Error Azimut    : e_Az = [(F1 + F3) - (F0 + F2)] / 2                   │
  │                                                                               │
  │  6. Actualización de Lazo PI por Eje:                                         │
  │     ├─ |e| ≤ 5 (Deadband)       ──► PWM = 0, Integrador = 0                   │
  │     ├─ Clamping Anti-Windup     ──► I[k] = clamp(I[k-1] + e, -400, +400)      │
  │     ├─ Señal de Control         ──► u = Kp · e + Ki · I                       │
  │     ├─ Protección Dead-Time     ──► Cambio de signo requiere 40 ms a PWM = 0  │
  │     └─ Aplicación LEDC          ──► PWM = min(|u|, 1023), DIR = GPIO Sentido  │
  │                                                                               │
  │  7. Despacho Asíncrono de Telemetría (cada 500 ms) y Heartbeat LED            │
  │  8. Recarga automática de Watchdog Timer (WDT)                                │
  └───────────────────────────────────────────────────────────────────────────────┘
```

### Principios Arquitectónicos y Patrones de Diseño

1. **Desacoplamiento Absoluto de Configuración (`config.h`):**  
   El código en [`src/main_tracker.cpp`](src/main_tracker.cpp) se encuentra 100% libre de valores numéricos codificados (*magic numbers*). Todos los tiempos de muestreo, umbrales de tensión, pines de GPIO, ganancias de control y parámetros de seguridad residen como constantes en tiempo de compilación (`constexpr`) en [`include/config.h`](include/config.h).
2. **Capa de Abstracción de Hardware Dual (ESP-IDF / Arduino Core 2.x & 3.x):**  
   Implementación de compatibilidad transversal mediante macros condicionales para la gestión del periférico LEDC (`ledcAttachPin` en core 2.x frente a `ledcAttachChannel` en core 3.x), permitiendo compilar en cualquier versión de SDK sin modificaciones.
3. **Planificación Temporal No-Acumulativa:**  
   El planificador cíclico ejecuta a período fijo $T_s = 20\text{ ms}$ utilizando aritmética de punto fijo `lastTick += CONTROL_PERIOD_MS`. Si el procesamiento sufre latencia inesperada, detecta el desfase, incrementa el contador de fallas `overruns` y sincroniza con el reloj de tiempo real del procesador.
4. **Defensa en Profundidad (Fail-Safe Prioritario):**  
   En la subrutina `setup()`, las salidas de potencia PWM y sentido se fuerzan a nivel bajo y se inicializan **antes** que cualquier otro subsistema periférico, garantizando que los motores jamás se activen accidentalmente durante el arranque o transitorios de carga de memoria.

---

## 🛡️ Matriz de Reglas Críticas de Dominio & Seguridad

| Parámetro / Condición | Valor Límite | Razón Técnica / Comportamiento Inmutable |
|---|:---:|---|
| **Canales ADC Permitidos** | GPIO 34, 35, 36, 39 | **ADC1 Exclusivo:** Los pines de ADC2 quedan eléctricamente inutilizados por el subsistema SAR si se inicializa el stack WiFi/Bluetooth del ESP32. |
| **Strapping Pins Restringidos** | GPIO 0, 2, 12, 15 | GPIO 0 y 2 controlan el arranque en bootloader. Se reserva GPIO 2 únicamente para el LED status (sin cargas externas); GPIO 14 (DIR_EL) emite transitorios en boot pero es inocuo con ENA/ENB en reposo. |
| **Rango de Tensión de Entrada** | $0.0\text{ V} - 3.3\text{ V}$ | Atenuación configurada en `ADC_11db`. Tensiones superiores a 3.3V dañan permanentemente la compuerta analógica del SoC. |
| **Umbral de Noche (`NIGHT`)** | $Promedio < 40\text{ ctas}$ ($V_{in} \approx 130\text{ mV}$) | Si la iluminación decae por 10 segundos continuos, el seguidor entra en modo reposo para evitar gasto innecesario de energía. Histéresis de salida: $> 80\text{ ctas}$. |
| **Falla de Sensor (`SENSOR_FAULT`)** | $Canal < 10\text{ ctas}$ con luz ambiente | Si con luz diurna ($avg \ge 40$) un sensor cae a $<10$ cuentas por más de $200\text{ ms}$, se asume cable desconectado o corto a GND. Parada total de motores inmediata. |
| **Límite Anti-Windup ($Reset_{aw}$)** | $\pm 400.0\text{ ctas}$ | El término integral no puede exceder $\pm 400$, equivalente a una contribución máxima de saturación de $K_i \cdot 400 = 40\text{ ctas}$ PWM. |
| **Banda Muerta ($DeadBand$)** | $|e| \le 5.0\text{ ctas}$ | Errores menores a 5 cuentas apagan el PWM y reinician el acumulador integral a cero para suprimir vibraciones mecánicas. |
| **Tiempo Muerto de Inversión** | $\ge 40\text{ ms}$ | Al detectar inversión del sentido del error, se suspende la energía al motor durante 40 ms para permitir la descarga inductiva de la fuerza contraelectromotriz (BEMF). |

---

## 🔌 Diseño Electrónico, Esquemático y PCB (KiCad)

### 1. Diagrama Esquemático del Circuito

<p align="center">
  <img src="assets/schematic.png" alt="Diagrama Esquemático del Circuito - Sun Tracker ESP32 (KiCad)" width="960">
</p>
<p align="center">
  <em>Esquemático eléctrico completo: divisores LDR a ADC1, optoaislamiento cuádruple U5, driver L298N, protección flyback 1N5822 y regulación LM7805.</em>
</p>

### 2. Implementación Física y Ruteo de la Placa (`SUNTRACKER V1`)

<p align="center">
  <img src="assets/pcb_3d.png" alt="Render 3D de Componentes y Placa - Sun Tracker V1 (KiCad)" width="880">
</p>
<p align="center">
  <em>Vista fotorrealista 3D de la placa ensamblada en KiCad con zócalos para ESP32 DevKit V1, driver L298N, optoacoplador, diodos Schottky y borneras.</em>
</p>

<p align="center">
  <img src="assets/pcb_design.png" alt="Diseño y Ruteo Bi-Capa de PCB - Sun Tracker V1 (KiCad)" width="880">
</p>
<p align="center">
  <em>Ruteo bi-capa (Top Layer en rojo / Bottom Layer en azul) con plano de masa común (GND) y trazos de potencia ensanchados.</em>
</p>

### Especificaciones Técnicas del Hardware

El hardware del seguidor solar fue diseñado íntegramente en **KiCad**, integrando la etapa de control digital, aislamiento galvánico, acondicionamiento de señales y potencia motriz en una placa de circuito impreso dedicada de doble cara:

- **Unidad de Control:** Zócalo hembra dedicado para módulo **ESP32 DOIT DevKit V1** de 30 pines, aislando las líneas analógicas de sensado en **ADC1** respecto a las líneas de conmutación de potencia.
- **Aislamiento Galvánico Óptico:** Optoacoplador cuádruple (**U5**) con red de polarización (`R5` a `R12`), desacoplando eléctricamente los GPIOs del microcontrolador (3.3V) respecto a las entradas lógicas del driver de potencia (5V/9V) para inmunidad total frente a ruido inductivo.
- **Etapa de Potencia Integrada:** Driver de potencia doble **L298N** (`U1`), configurado para control bidireccional independiente de dos motores DC (Azimut y Elevación) con alimentación de entrada de 9V a 12V (`J5 - Input 9v`).
- **Supresión de Transitorios Inductivos:** Red perimetral de 8 diodos Schottky de conmutación rápida **1N5822** (`D1` a `D8` / `D10`) como diodos de rueda libre (*flyback*) para protección del puente H contra picos de fuerza contraelectromotriz (BEMF).
- **Acondicionamiento de Señal (Front-End Óptico):** Conector header `Conn_01x05_Pin` (`J8`) acoplado a la red de divisores resistivos con resistencias de precisión de $4.7\text{ k}\Omega$ (`R1` a `R4`) para los 4 sensores LDR alimentados desde los 3.3V regulados.
- **Regulación y Filtrado de Tensión:** Regulador lineal en cápsula TO-220 (**LM7805** / `U2`) protegido con diodo Schottky de polaridad inversa (`D10`), capacitor electrolítico de entrada `C6` ($100\ \mu\text{F}$) y filtros cerámicos/electrolíticos multipunto (`C1` a `C5`) para alta estabilidad eléctrica.
- **Borneras Industriales:** Bornes a tornillo de paso estándar para `Output MOTORA` (`J1`), `Output MOTORB` (`J2`) y entrada principal de energía (`J5`).
- **Topología de Ruteo:** Placa de doble cara (pistas rojas en capa superior *Top Layer*, pistas azules en capa inferior *Bottom Layer*) con plano de masa unificado (`GND`) y trazos de potencia ensanchados para soportar corrientes de pico de arranque.

> 👥 **Autores del Diseño de PCB (Cátedra TD2 - 2026):**  
> **Martín Crespo · Sofía Ramírez · Matías Revetria · Juan Dominici**

---

## 📂 Estructura del Repositorio

```
martincrespo77-paneles-solares-pcb-esp32/
├── platformio.ini              # Archivo de configuración central de compilación PlatformIO (core fijado 2.0.17)
├── assets/                     # Recursos gráficos vectoriales nativos para documentación técnica
│   ├── logo.svg                # Banner Hero dark-tech con isotipo vectorial y badges de stack
│   ├── architecture.svg        # Diagrama de arquitectura por capas (Niveles 1 a 5 con código cromático)
│   ├── schematic.png           # Diagrama esquemático completo del circuito electrónico en KiCad
│   ├── pcb_3d.png              # Render 3D fotorrealista de la placa ensamblada en KiCad (SUNTRACKER V1)
│   └── pcb_design.png          # Diseño y ruteo bi-capa de la placa de circuito impreso en KiCad
├── include/                    # Cabeceras del proyecto
│   └── config.h                # Parametrización maestra: pines GPIO, frecuencias LEDC, ganancias PI y umbrales
├── src/                        # Código fuente del firmware
│   └── main_tracker.cpp        # Lógica central del lazo PI, FSM de seguridad y scheduler determinístico
├── Kicad/                      # Archivos de diseño de hardware y placa de circuito impreso
│   └── Control de panel/       # Proyecto KiCad: esquemáticos (.kicad_sch) y ruteo PCB (.kicad_pcb)
│       └── lib/                # Huellas (footprints) y símbolos del zócalo ESP32 DevKit V1 de 30 pines
├── docs/                       # Documentación técnica, manuales y trazabilidad académica
│   ├── CONTEXTO_TD2_SUN_TRACKER.md          # Especificación formal de migración y trazabilidad con el sistema AVR
│   ├── DOCUMENTO_TECNICO_TD2_SUN_TRACKER.md # Modelo matemático detallado y análisis de incertidumbres
│   ├── PLANMODE_ARMADO_TD2.md               # Procedimiento de prueba y puesta en marcha en banco de trabajo
│   ├── img/                                 # Fotografías, esquemas y capturas de circuitos auxiliares
│   └── legacy/                              # Material histórico del sistema original (ATmega168/328)
│       ├── UNDEFI 263 - Informe Final.pdf   # Informe técnico científico base del lazo PI original
│       ├── circuito/                        # Esquemáticos del hardware AVR previo (L298HN + CD4053)
│       └── firmware_avr/                    # Código fuente en C para Atmel Studio del proyecto legado
└── test/                       # Suites de pruebas automatizadas y stubs de verificación
    └── README                  # Especificaciones para ejecución de pruebas unitarias con Unity / PlatformIO
```

---

## ⚡ Puesta en Marcha (Quickstart)

### Requisitos Previos

- [VS Code](https://code.visualstudio.com/) con la extensión [PlatformIO IDE](https://platformio.org/) instalada, o **PlatformIO Core CLI** en la terminal.
- Cable micro-USB con líneas de datos completas conectado al puerto del ESP32 DevKit V1.
- Acceso a puerto serie COM con permisos de escritura/lectura.

### Mapeo de Parámetros en [`include/config.h`](include/config.h)

| Parámetro | Valor por Defecto | Descripción |
|---|:---:|---|
| `CONTROL_PERIOD_MS` | `20` | Período de muestreo determinístico del lazo ($T_s = 20\text{ ms} \equiv 50\text{ Hz}$). |
| `KP_AZ`, `KP_EL` | `5.0f` | Ganancia proporcional para azimut y elevación. |
| `KI_AZ`, `KI_EL` | `0.1f` | Ganancia integral discreta (equivalente continuo $K_i / T_s = 5\text{ s}^{-1}$). |
| `RESET_AW` | `400.0f` | Límite absoluto de saturación del acumulador integral. |
| `DEAD_BAND` | `5.0f` | Banda muerta en cuentas ADC (escala 10 bits). |
| `LEDC_FREQ_HZ` | `1000` | Frecuencia de modulación PWM para driver L298N ($1\text{ kHz}$). |
| `NIGHT_ENTER_LEVEL` | `40` | Umbral inferior de luz para entrada en estado nocturno ($~130\text{ mV}$). |
| `NIGHT_EXIT_LEVEL` | `80` | Umbral de salida de modo nocturno con histéresis ($~260\text{ mV}$). |
| `DIR_CHANGE_DEADTIME_MS`| `40` | Retardo de seguridad con PWM a cero al invertir giro de motor. |

### Comandos de Compilación y Flasheo

Abre una terminal PowerShell o Bash en la raíz del proyecto y ejecuta:

```powershell
# 1. Compilación estricta del firmware (Entorno normal con auto-reset DTR/RTS)
pio run -e tracker

# 2. Carga del binario al microcontrolador ESP32
pio run -e tracker -t upload

# 3. Apertura del monitor serie de telemetría a 115200 baudios
pio device monitor -e tracker
```

> 💡 **Placas con circuito de auto-reset rebelde:**  
> Si el programador serie del ESP32 no conmuta automáticamente al modo bootloader, compila y sube utilizando el perfil manual:
> ```powershell
> pio run -e tracker_manual -t upload
> ```
> *Mantén presionado el pulsador **BOOT** en la placa cuando la consola muestre `Connecting........_____` y suéltalo al comenzar la transferencia.*

---

## 🧪 Pruebas, Calibración & Telemetría

### Verificación Estricta de Código

El proyecto compila bajo estándares estrictos definidos en [`platformio.ini`](platformio.ini):
```ini
build_src_flags =
    -Wall
    -Wextra
    -Werror
```
Para ejecutar un chequeo de sintaxis estática y validación de tipos sin necesidad de placa conectada:
```powershell
pio check
```

### Formato de Telemetría Serial en Vivo

Cada $500\text{ ms}$, el firmware emite por el puerto UART un paquete de telemetría estructurado sin interrumpir la cadencia del lazo de $20\text{ ms}$:

```text
============================================
 TD2 - Sun Tracker ESP32  |  boot OK
 Kp=5.00 Ki=0.10 Reset_aw=400 DB=5 Ts=20ms
 Finales de carrera: NO
============================================
[   12500] TRACK F= 512  530  498  515 | eAz= +17.5 eEl= -14.5 | iAz= +35.0 iEl= -29.0 | pwmAz=+  91 pwmEl=-  75 | ovr=0
[   13000] TRACK F= 518  522  510  514 | eAz=  +4.0 eEl=  -3.0 | iAz=   0.0 iEl=   0.0 | pwmAz=+   0 pwmEl=+   0 | ovr=0
```

**Interpretación de Campos:**
- `[ 12500]`: Estampa de tiempo en milisegundos desde el encendido (`millis()`).
- `TRACK`: Estado actual de la FSM (`TRACK`, `NIGHT` o `FAULT`).
- `F= 512 530 498 515`: Lecturas instantáneas normalizadas de LDRs ($F_0, F_1, F_2, F_3$).
- `eAz= +17.5 eEl= -14.5`: Errores cinemáticos diferenciales calculados.
- `iAz= +35.0 iEl= -29.0`: Estado actual de los acumuladores integrales.
- `pwmAz=+ 91 pwmEl=- 75`: Magnitud y signo del PWM aplicado a los motores.
- `ovr=0`: Contador acumulativo de retrasos de ciclo (*loop overruns*).

### Protocolo de Calibración en Banco de Trabajo

1. **Paso 1 (Lógica y UART):** Conectar la placa sin etapas de potencia ni motores. Verificar el banner de inicialización y que los 4 canales LDR oscilen uniformemente ante luz difusa.
2. **Paso 2 (Validación de Signos):**
   - Sombrear manualmente el cuadrante inferior ($F_2, F_3$): $e_{El}$ debe resultar fuertemente negativo, activando PWM en dirección correctiva.
   - Sombrear el lado izquierdo ($F_0, F_2$): $e_{Az}$ debe resultar positivo.
3. **Paso 3 (Inyección de Fallas):**
   - Desconectar el pin de $F_0$: El sistema transiciona a `[STATE] TRACK -> FAULT` en exactamente 200 ms y apaga ambos motores. El LED onboard pasa a estado encendido continuo.
   - Tapar la totalidad de los sensores con un paño negro: A los 10 segundos continuos, el sistema entra en modo reposo nocturno (`NIGHT`).
4. **Paso 4 (Potencia y Giro):** Alimentar el puente H con 9V–12V y verificar con un foco móvil que el soporte persigue la fuente de luz. Si un eje gira en dirección opuesta, alternar `DIR_AZ_POSITIVE_LEVEL` o `DIR_EL_POSITIVE_LEVEL` en [`include/config.h`](include/config.h) sin alterar el conexionado físico.

---

## 📚 Enlaces & Documentación Técnica Relacionada

- 📄 [**Contexto & Trazabilidad de Migración:**](docs/CONTEXTO_TD2_SUN_TRACKER.md) Análisis exhaustivo del pasaje de arquitectura AVR a ESP32, balance de hardware y dependencias.
- 📐 [**Especificación Técnica & Modelado Matemático:**](docs/DOCUMENTO_TECNICO_TD2_SUN_TRACKER.md) Ecuaciones diferenciales, discretización del lazo PI y deducción de constantes.
- 🛠️ [**Guía de Puesta en Marcha en Banco:**](docs/PLANMODE_ARMADO_TD2.md) Procedimiento metódico por etapas para pruebas seguras de electrónica y mecánica.
- 🖨️ [**Diseño Esquemático y PCB KiCad:**](Kicad/Control%20de%20panel/) Archivos de fabricación de la placa adaptadora para ESP32 DevKit V1 de 30 pines.
- 🏛️ [**Informe Técnico Original UNDEFI 263 (PDF):**](docs/legacy/UNDEFI%20263%20-%20Informe%20Final.pdf) Documentación científica e histórica del proyecto original en ATmega.

---

<p align="center">
  <sub>Desarrollado para la cátedra de <b>Técnicas Digitales 2</b> · <b>Facultad de Ingeniería del Ejército (FIE)</b> · 2026<br>
  <b>Autores:</b> Martín Crespo · Sofía Ramírez · Matías Revetria · Juan Dominici</sub>
</p>
