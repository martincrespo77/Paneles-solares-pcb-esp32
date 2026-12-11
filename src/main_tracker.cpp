/**
 * @file    main_tracker.cpp
 * @brief   Sun Tracker ESP32 — Tecnicas Digitales 2
 * @details Porta el controlador PI del firmware AVR (ATmega168/328, popo.c) a
 *          ESP32 DOIT DevKit V1 con PlatformIO/Arduino. Pines y calibracion en
 *          include/config.h.
 *
 *
 * Arquitectura: loop() no bloqueante, planificado con millis() a Ts fijo.
 * Estados: TRACKING (lazo PI activo), NIGHT (oscuridad, motores parados),
 *          SENSOR_FAULT (LDR desconectado, motores parados).
 */


#include <Arduino.h>
#include "config.h"

// ============================================================================
// PWM — capa de compatibilidad Arduino-ESP32 2.x / 3.x
// ============================================================================
// El core 3.x elimino ledcSetup()/ledcAttachPin() y ledcWrite() pasa a
// recibir el pin. Asi el firmware compila con ambos.
static void pwmInit(uint8_t pin, uint8_t ch) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttachChannel(pin, LEDC_FREQ_HZ, LEDC_RES_BITS, ch);
#else
    ledcSetup(ch, LEDC_FREQ_HZ, LEDC_RES_BITS);
    ledcAttachPin(pin, ch);
#endif
}

static void pwmWrite(uint8_t pin, uint8_t ch, uint32_t duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    (void)ch;
    ledcWrite(pin, duty);
#else
    (void)pin;
    ledcWrite(ch, duty);
#endif
}

// ============================================================================
// EJE (azimut / elevacion)
// ============================================================================
struct Axis {
    float       kp;
    float       ki;
    uint8_t     pinA;
    uint8_t     pinB;
    uint8_t     chA;
    uint8_t     chB;
    bool        invert;         // true → u >= 0 se aplica por la entrada B

    // Estado
    float    integral;
    int8_t   dirSign;       // sentido habilitado: +1, -1, 0 (ninguno aun)
    uint32_t lastDriveMs;   // ultimo instante con PWM > 0
    int      pwm;           // ultima salida aplicada (telemetria)
    float    err;           // ultimo error recibido (telemetria)
    float    u;             // ultima salida del PI antes de saturar (telemetria)
};

static Axis axisAz = {KP_AZ, KI_AZ, PIN_AZ_A, PIN_AZ_B, LEDC_CH_AZ_A, LEDC_CH_AZ_B,
                      AZ_INVERT, 0.0f, 0, 0, 0, 0.0f, 0.0f};
static Axis axisEl = {KP_EL, KI_EL, PIN_EL_A, PIN_EL_B, LEDC_CH_EL_A, LEDC_CH_EL_B,
                      EL_INVERT, 0.0f, 0, 0, 0, 0.0f, 0.0f};

/** Aplica el duty en la entrada del sentido `sign`; la otra queda en 0. */
static void driveAxis(const Axis& ax, int8_t sign, uint32_t duty) {
    const bool useA = (sign > 0) != ax.invert;
    pwmWrite(ax.pinA, ax.chA, (sign != 0 && useA)  ? duty : 0);
    pwmWrite(ax.pinB, ax.chB, (sign != 0 && !useA) ? duty : 0);
}

/** Motor detenido (ambas entradas en 0) e integrador en cero. */
static void stopAxis(Axis& ax) {
    driveAxis(ax, 0, 0);
    ax.pwm      = 0;
    ax.integral = 0.0f;
    ax.u        = 0.0f;
}

/**
 * Un paso del PI (PID_Azim.c / PID_Elev.c) + etapa de salida.
 *
 *   |e| <= DEAD_BAND → parado, I = 0
 *   I = sat(I + e, ±RESET_AW)
 *   u = Kp·e + Ki·I ;  PWM = min(|trunc(u)|, PWM_MAX) ;  sentido = signo(u)
 *
 * No hay riesgo de overflow: |e| <= 1023, |I| <= 400 → |u| <= 5155 en float.
 */
static void updateAxis(Axis& ax, float error, uint32_t now) {
    if (fabsf(error) <= DEAD_BAND) {
        stopAxis(ax);
        return;
    }

    ax.integral = constrain(ax.integral + error, -RESET_AW, RESET_AW);
    const float u = ax.kp * error + ax.ki * ax.integral;
    ax.u = u;

    // Truncado a entero igual que el (int) del AVR; u >= 0 → sentido positivo.
    const int    raw  = static_cast<int>(u);
    const int8_t sign = (raw >= 0) ? 1 : -1;
    int          duty = min(abs(raw), PWM_MAX);

    // Inversion de giro: esperar con PWM = 0 para no invertir un motor en
    // marcha (pico de corriente en el puente H).
    if (duty > 0 && sign != ax.dirSign) {
        if (ax.dirSign != 0 && now - ax.lastDriveMs < DIR_CHANGE_DEADTIME_MS) {
            duty = 0;
        } else {
            ax.dirSign = sign;
        }
    }

    driveAxis(ax, ax.dirSign, static_cast<uint32_t>(duty));
    ax.pwm = duty;
    if (duty > 0) ax.lastDriveMs = now;
}

// ============================================================================
// SENSORES
// ============================================================================
/** Promedia ADC_SAMPLES lecturas calibradas (mV) y reescala a 0..1023. */
static int readLdr(uint8_t pin) {
    uint32_t mv = 0;
    for (uint8_t i = 0; i < ADC_SAMPLES; ++i) mv += analogReadMilliVolts(pin);
    mv /= ADC_SAMPLES;
    const uint32_t counts = (mv * ADC_MAX_COUNT + ADC_FULL_MV / 2) / ADC_FULL_MV;
    return static_cast<int>(min<uint32_t>(counts, ADC_MAX_COUNT));
}

// ============================================================================
// MAQUINA DE ESTADOS DE SEGURIDAD
// ============================================================================
enum class State : uint8_t { TRACKING, NIGHT, SENSOR_FAULT };

static const char* stateName(State s) {
    switch (s) {
        case State::TRACKING:     return "TRACK";
        case State::NIGHT:        return "NIGHT";
        case State::SENSOR_FAULT: return "FAULT";
    }
    return "?";
}

/** Condicion que debe sostenerse `holdMs` seguidos para confirmarse. */
struct Confirm {
    bool     pending = false;
    uint32_t since   = 0;

    bool update(bool cond, uint32_t now, uint32_t holdMs) {
        if (!cond) {
            pending = false;
            return false;
        }
        if (!pending) {
            pending = true;
            since   = now;
        }
        return now - since >= holdMs;
    }
    void reset() { pending = false; }
};

static State   state = State::TRACKING;
static Confirm nightEnter, nightExit, faultEnter, faultClear;

static void setState(State next) {
    if (next == state) return;
    Serial.printf("[STATE] %s -> %s\n", stateName(state), stateName(next));
    state = next;
    nightEnter.reset();
    nightExit.reset();
    faultEnter.reset();
    faultClear.reset();
    if (state != State::TRACKING) {
        stopAxis(axisAz);
        stopAxis(axisEl);
    }
}

static void updateState(int avg, int minF, uint32_t now) {
    switch (state) {
        case State::TRACKING:
            if (nightEnter.update(avg < NIGHT_ENTER_LEVEL, now, NIGHT_CONFIRM_MS)) {
                setState(State::NIGHT);
            } else if (faultEnter.update(avg >= NIGHT_ENTER_LEVEL && minF < SENSOR_MIN_VALID,
                                         now, SENSOR_FAULT_CONFIRM_MS)) {
                setState(State::SENSOR_FAULT);
            }
            break;
        case State::NIGHT:
            if (nightExit.update(avg > NIGHT_EXIT_LEVEL, now, NIGHT_CONFIRM_MS))
                setState(State::TRACKING);
            break;
        case State::SENSOR_FAULT:
            if (faultClear.update(minF >= SENSOR_MIN_VALID, now, SENSOR_FAULT_CLEAR_MS))
                setState(State::TRACKING);
            break;
    }
}

/** TRACK: parpadeo 1 Hz | NIGHT: destello corto | FAULT: fijo. */
static void updateStatusLed(uint32_t now) {
    const uint32_t phase = now % HEARTBEAT_PERIOD_MS;
    bool on = false;
    switch (state) {
        case State::TRACKING:     on = phase < HEARTBEAT_PERIOD_MS / 2;  break;
        case State::NIGHT:        on = phase < HEARTBEAT_PERIOD_MS / 20; break;
        case State::SENSOR_FAULT: on = true;                             break;
    }
    digitalWrite(PIN_STATUS, on ? HIGH : LOW);
}

// ============================================================================
// TELEMETRIA DE BANCO (BENCH_MODE)
// ============================================================================
#if BENCH_MODE
static int countsToMv(int counts) {
    return (counts * static_cast<int>(ADC_FULL_MV) + ADC_MAX_COUNT / 2) / ADC_MAX_COUNT;
}

/**
 * Una linea por eje: error, integral, salida del PI, nivel en cada entrada
 * del L298N y el sentido pedido en palabras (segun que LDR recibe mas luz).
 */
static void printAxisBench(const char* name, const Axis& ax,
                           const char* inA, const char* inB,
                           const char* posDir, const char* negDir) {
    const bool useA = (ax.dirSign > 0) != ax.invert;
    const int  pct  = (ax.pwm * 100 + PWM_MAX / 2) / PWM_MAX;
    const int  dutyA = (ax.pwm > 0 && useA)  ? ax.pwm : 0;
    const int  dutyB = (ax.pwm > 0 && !useA) ? ax.pwm : 0;

    char action[40];
    if (state != State::TRACKING) {
        snprintf(action, sizeof(action), "PARADO (estado %s)", stateName(state));
    } else if (fabsf(ax.err) <= DEAD_BAND) {
        snprintf(action, sizeof(action), "PARADO (zona muerta)");
    } else if (ax.pwm == 0) {
        snprintf(action, sizeof(action), "PARADO (espera inversion)");
    } else {
        snprintf(action, sizeof(action), "GIRA hacia %s %3d%%",
                 ax.dirSign > 0 ? posDir : negDir, pct);
    }

    Serial.printf(" %s  e=%+6.1f  I=%+6.1f  u=%+7.1f | %s=%4d %s=%4d | %s\n",
                  name, ax.err, ax.integral, ax.u, inA, dutyA, inB, dutyB, action);
}

static void printBench(uint32_t now, int F0, int F1, int F2, int F3,
                       int avg, int minF, uint32_t overruns) {
    const int maxF = max(max(F0, F1), max(F2, F3));
    Serial.printf("---- t=%7.1fs  estado=%s  ovr=%lu ----\n",
                  now / 1000.0f, stateName(state), static_cast<unsigned long>(overruns));
    Serial.printf(" LDR  sup.izq F0=%4d (%4d mV)   sup.der F1=%4d (%4d mV)\n",
                  F0, countsToMv(F0), F1, countsToMv(F1));
    Serial.printf("      inf.izq F2=%4d (%4d mV)   inf.der F3=%4d (%4d mV)\n",
                  F2, countsToMv(F2), F3, countsToMv(F3));
    Serial.printf("      prom=%4d  min=%4d  max=%4d  dispersion=%4d\n",
                  avg, minF, maxF, maxF - minF);
    printAxisBench("AZ", axisAz, "IN1", "IN2", "DER", "IZQ");
    printAxisBench("EL", axisEl, "IN3", "IN4", "ABAJO", "ARRIBA");
    Serial.println(" [Enter] = nueva medicion");
}

/** true si llego Enter por el monitor serie. Descarta el resto de la entrada
 *  (el monitor puede mandar CR+LF: cuenta como una sola pulsacion). */
static bool enterPressed() {
    bool pressed = false;
    while (Serial.available() > 0) {
        const int c = Serial.read();
        if (c == '\r' || c == '\n') pressed = true;
    }
    return pressed;
}
#endif

// ============================================================================
// SETUP
// ============================================================================
void setup() {
    // Salidas de potencia primero: motores parados lo antes posible.
    pwmInit(PIN_AZ_A, LEDC_CH_AZ_A);
    pwmInit(PIN_AZ_B, LEDC_CH_AZ_B);
    pwmInit(PIN_EL_A, LEDC_CH_EL_A);
    pwmInit(PIN_EL_B, LEDC_CH_EL_B);
    stopAxis(axisAz);
    stopAxis(axisEl);

    pinMode(PIN_STATUS, OUTPUT);  digitalWrite(PIN_STATUS, LOW);

    // ADC: 12 bits, atenuacion 11 dB (rango util ~0.15..2.45 V lineal)
    analogReadResolution(12);
    analogSetPinAttenuation(PIN_F0, ADC_11db);
    analogSetPinAttenuation(PIN_F1, ADC_11db);
    analogSetPinAttenuation(PIN_F2, ADC_11db);
    analogSetPinAttenuation(PIN_F3, ADC_11db);

    // Buffer TX para que la telemetria no bloquee el lazo (debe ir antes de begin)
    Serial.setTxBufferSize(1024);
    Serial.begin(115200);
    Serial.println();
    Serial.println("============================================");
    Serial.println(" TD2 - Sun Tracker ESP32  |  boot OK");
    Serial.printf(" Kp=%.2f Ki=%.2f Reset_aw=%.0f DB=%.0f Ts=%lums\n",
                  KP_AZ, KI_AZ, RESET_AW, DEAD_BAND,
                  static_cast<unsigned long>(CONTROL_PERIOD_MS));
#if BENCH_MODE
    Serial.println(" MODO BANCO: presionar Enter para medir");
#endif
    Serial.println("============================================");

#if USE_LOOP_WDT
    enableLoopWDT();   // se alimenta automaticamente al terminar cada loop()
#endif
}

// ============================================================================
// LOOP — planificador no bloqueante a Ts = CONTROL_PERIOD_MS
// ============================================================================
void loop() {
    static uint32_t lastTick      = 0;
    static uint32_t lastTelemetry = 0;
    static uint32_t overruns      = 0;

    const uint32_t now = millis();
    updateStatusLed(now);

    if (now - lastTick < CONTROL_PERIOD_MS) return;
    lastTick += CONTROL_PERIOD_MS;               // sin deriva acumulada
    if (now - lastTick >= CONTROL_PERIOD_MS) {   // atraso > 1 periodo: resincronizar
        lastTick = now;
        ++overruns;
    }

    // 1. Sensores (Leo_Fotos.c) — escala 10 bits
    const int F0 = readLdr(PIN_F0);
    const int F1 = readLdr(PIN_F1);
    const int F2 = readLdr(PIN_F2);
    const int F3 = readLdr(PIN_F3);

    const int avg  = (F0 + F1 + F2 + F3) / 4;
    const int minF = min(min(F0, F1), min(F2, F3));

    // 2. Supervision (noche / sensor desconectado)
    updateState(avg, minF, now);

    // 3. Error (PID_Elev.c / PID_Azim.c). Division en float; el AVR truncaba.
    //    Elevacion: inferior (F2+F3) - superior (F0+F1)
    //    Azimut:    derecha  (F1+F3) - izquierda (F0+F2)
    const float errEl = static_cast<float>(F2 + F3 - F0 - F1) / 2.0f;
    const float errAz = static_cast<float>(F1 + F3 - F0 - F2) / 2.0f;
    axisEl.err = errEl;
    axisAz.err = errAz;

    // 4. Lazo PI + salida al puente H
    if (state == State::TRACKING) {
        updateAxis(axisEl, errEl, now);
        updateAxis(axisAz, errAz, now);
    }

    // 5. Telemetria
#if BENCH_MODE
    // Modo banco: un reporte por cada Enter en el monitor serie.
    (void)lastTelemetry;
    if (enterPressed()) {
        printBench(now, F0, F1, F2, F3, avg, minF, overruns);
    }
#else
    if (now - lastTelemetry >= TELEMETRY_PERIOD_MS) {
        lastTelemetry = now;
        Serial.printf(
            "[%8lu] %s F=%4d %4d %4d %4d | eAz=%+6.1f eEl=%+6.1f"
            " | iAz=%+6.1f iEl=%+6.1f | pwmAz=%c%4d pwmEl=%c%4d | ovr=%lu\n",
            static_cast<unsigned long>(now), stateName(state), F0, F1, F2, F3,
            errAz, errEl, axisAz.integral, axisEl.integral,
            axisAz.dirSign < 0 ? '-' : '+', axisAz.pwm,
            axisEl.dirSign < 0 ? '-' : '+', axisEl.pwm,
            static_cast<unsigned long>(overruns));
    }
#endif
}
