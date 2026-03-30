// ── En PlatformIO es obligatorio incluir Arduino.h explícitamente ──
#include <Arduino.h>

// ── Librerías BLE del framework ESP32-Arduino ─────────────────
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>   // Descriptor 0x2902: necesario para NOTIFY

// ─────────────────────────────────────────────────────────────
//  CONSTANTES
// ─────────────────────────────────────────────────────────────

// Pines de hardware
static constexpr int ADC_PIN = 36;   // GPIO36 (VP) – entrada analógica
static constexpr int LED_PIN = 2;    // LED azul integrado en la placa

// UUIDs  (genera los tuyos en https://www.uuidgenerator.net/)
static const char* SERVICE_UUID    = "4fafc201-1fb5-459e-8fcc-c5c9c331914b";
static const char* CHAR_READ_UUID  = "beb5483e-36e1-4688-b7f5-ea07361b26a8";
static const char* CHAR_WRITE_UUID = "beb5483f-36e1-4688-b7f5-ea07361b26a8";

// ─────────────────────────────────────────────────────────────
//  VARIABLES GLOBALES
// ─────────────────────────────────────────────────────────────
static bool deviceConnected    = false;  // Hay un cliente conectado ahora
static bool oldDeviceConnected = false;  // Estado del ciclo anterior

static BLEServer*         pServer    = nullptr;
static BLECharacteristic* pCharRead  = nullptr;
static BLECharacteristic* pCharWrite = nullptr;

// Variables para el envío automático sin delay
static unsigned long lastNotifyTime = 0;
static const unsigned long NOTIFY_INTERVAL = 1000;  // 1 segundo = 1000 ms

// ─────────────────────────────────────────────────────────────
//  CALLBACKS DEL SERVIDOR BLE
//  Se disparan en eventos de conexión / desconexión
// ─────────────────────────────────────────────────────────────
class MyServerCallbacks : public BLEServerCallbacks {
public:
  void onConnect(BLEServer* pSrv) override {
    deviceConnected = true;
    Serial.println("[BLE] Cliente conectado.");
  }

  void onDisconnect(BLEServer* pSrv) override {
    deviceConnected = false;
    Serial.println("[BLE] Cliente desconectado.");
  }
};

// ─────────────────────────────────────────────────────────────
//  CALLBACKS DE LA CARACTERÍSTICA DE ESCRITURA
//  Se dispara cuando el cliente envía datos al ESP32
// ─────────────────────────────────────────────────────────────
class MyWriteCallbacks : public BLECharacteristicCallbacks {
public:
  void onWrite(BLECharacteristic* pChar) override {
    std::string value = pChar->getValue();

    if (value.empty()) {
      Serial.println("[LED] Escritura vacía recibida, ignorando.");
      return;
    }

    char cmd = value[0];   // Usamos el primer byte como comando

    switch (cmd) {
      case '1':
        digitalWrite(LED_PIN, HIGH);
        Serial.println("[LED] Encendido  <- comando '1'");
        break;

      case '0':
        digitalWrite(LED_PIN, LOW);
        Serial.println("[LED] Apagado    <- comando '0'");
        break;

      default:
        Serial.printf("[LED] Comando desconocido: 0x%02X  "
                      "(usa '1' para ON, '0' para OFF)\n",
                      static_cast<uint8_t>(cmd));
        break;
    }
  }
};

// ─────────────────────────────────────────────────────────────
//  FUNCIÓN PARA ENVIAR NOTIFICACIÓN DEL ADC
// ─────────────────────────────────────────────────────────────
void sendAdcNotification() {
  if (!deviceConnected) {
    return;  // No hay nadie conectado, no enviamos
  }

  // Leer ADC: 12 bits → rango 0-4095
  int adcValue = analogRead(ADC_PIN);

  // Formatear como string ASCII
  char adcStr[8];
  snprintf(adcStr, sizeof(adcStr), "%d", adcValue);

  // Actualizar la característica y notificar al cliente
  pCharRead->setValue(adcStr);
  pCharRead->notify();

  Serial.printf("[ADC] NOTIFICACIÓN enviada: %d\n", adcValue);
}

// ─────────────────────────────────────────────────────────────
//  SETUP  –  se ejecuta una sola vez al arrancar
// ─────────────────────────────────────────────────────────────
void setup() {
  // ── 1. Puerto serie ───────────────────────────────────────
  Serial.begin(115200);
  Serial.println("\n========================================");
  Serial.println("  ESP32 BLE Server – Notificaciones automáticas");
  Serial.println("  ADC cada 1 segundo usando BLE2902");
  Serial.println("========================================");

  // ── 2. Configuración de pines ─────────────────────────────
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);   // LED apagado al inicio
  // GPIO36 es de solo entrada analógica: no requiere pinMode()

  // ── 3. Inicializar el stack BLE ───────────────────────────
  BLEDevice::init("ESP32-BLE-ADC");

  // ── 4. Crear servidor y asignarle sus callbacks ───────────
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  // ── 5. Crear el servicio BLE ──────────────────────────────
  BLEService* pService = pServer->createService(SERVICE_UUID);

  // ── 6. Característica de LECTURA + NOTIFY (ADC) ───────────
  pCharRead = pService->createCharacteristic(
    CHAR_READ_UUID,
    BLECharacteristic::PROPERTY_READ |
    BLECharacteristic::PROPERTY_NOTIFY
  );
  
  // ✅ IMPORTANTE: Añadir descriptor BLE2902 para que el cliente
  //    pueda suscribirse a las notificaciones
  pCharRead->addDescriptor(new BLE2902());
  pCharRead->setValue("0");   // Valor inicial

  // ── 7. Característica de ESCRITURA (LED) ─────────────────
  pCharWrite = pService->createCharacteristic(
    CHAR_WRITE_UUID,
    BLECharacteristic::PROPERTY_WRITE |
    BLECharacteristic::PROPERTY_WRITE_NR
  );
  pCharWrite->setCallbacks(new MyWriteCallbacks());

  // ── 8. Iniciar el servicio ────────────────────────────────
  pService->start();

  // ── 9. Configurar y arrancar el advertising ───────────────
  BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  pAdvertising->setMaxPreferred(0x12);
  BLEDevice::startAdvertising();

  Serial.println("[BLE] Servidor listo. Esperando conexion...");
  Serial.printf("[BLE] Nombre   : ESP32-BLE-ADC\n");
  Serial.printf("[BLE] Servicio : %s\n", SERVICE_UUID);
  Serial.printf("[BLE] Char ADC  : %s (READ | NOTIFY)\n", CHAR_READ_UUID);
  Serial.printf("[BLE] Char LED  : %s (WRITE)\n", CHAR_WRITE_UUID);
  Serial.println("\n📌 Para recibir notificaciones:");
  Serial.println("   - Conéctate con nRF Connect");
  Serial.println("   - En la característica ADC, pulsa el icono de suscripción");
  Serial.println("   - Verás valores cada 1 segundo automáticamente\n");
}

// ─────────────────────────────────────────────────────────────
//  LOOP  –  se ejecuta continuamente
//  NO contiene delay() que bloquee el envío de notificaciones
// ─────────────────────────────────────────────────────────────
void loop() {
  // ── A. Envío automático de notificaciones cada 1 segundo ──
  //     SIN usar delay() – esto permite que el resto del código
  //     siga ejecutándose sin bloquear.
  if (deviceConnected) {
    unsigned long ahora = millis();
    if (ahora - lastNotifyTime >= NOTIFY_INTERVAL) {
      lastNotifyTime = ahora;
      sendAdcNotification();
    }
  }

  // ── B. Reconexión automática tras desconexión ─────────────
  if (!deviceConnected && oldDeviceConnected) {
    delay(500);                    // Breve pausa para estabilizar
    pServer->startAdvertising();
    Serial.println("[BLE] Advertising reiniciado. Listo para nueva conexion.");
    oldDeviceConnected = false;
  }

  // ── C. Registrar nueva conexión ───────────────────────────
  if (deviceConnected && !oldDeviceConnected) {
    oldDeviceConnected = true;
  }

  // Pequeña pausa para no saturar el procesador
  // (no afecta al timer de notificaciones)
  delay(10);
}