#if !defined(ARDUINO_ARCH_ESP32)
  #error "This program requires an ESP32S3"
#endif

#include <Arduino.h>
#include <HardwareSerial.h>
// BLE headers provided by wrapper (NimBLE)
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_event.h>
#include <nvs_flash.h>
#include "opendroneid.h"
#include "odid_wifi.h"
#include <esp_timer.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// Buzzer configuration
#if defined(BOARD_OUISPY_RECON) && !defined(BOARD_OUISPY_XIAO)
#define BUZZER_PIN 40   // OUI-SPY Recon: carrier BZ1 / S3 Plus user LED
#else
#define BUZZER_PIN 3  // GPIO3 (D2) - PWM capable pin on Xiao ESP32 S3
#endif

// LED configuration
#define LED_PIN 21    // GPIO21 - Built-in orange LED on Xiao ESP32 S3 (inverted logic)

// Audio Configuration
#define DETECT_FREQ 1000  // Detection alert - high pitch (faster beeps)
#define HEARTBEAT_FREQ 600 // Heartbeat pulse frequency
#define DETECT_BEEP_DURATION 150 // Detection beep duration (faster)
#define HEARTBEAT_DURATION 100   // Short heartbeat pulse

struct id_data {
  uint8_t  mac[6];
  int      rssi;
  uint32_t last_seen;
  char     op_id[ODID_ID_SIZE + 1];
  char     uav_id[ODID_ID_SIZE + 1];
  double   lat_d;
  double   long_d;
  double   base_lat_d;
  double   base_long_d;
  int      altitude_msl;
  int      height_agl;
  int      speed;
  int      heading;
  int      flag;
};

void callback(void *, wifi_promiscuous_pkt_type_t);
void send_json_fast(const id_data *UAV);
void buzzerTask(void *parameter);

#define MAX_UAVS 32
// The drone table: PSRAM, allocated once by setup() before any callback or task that
// touches it starts (3.8 KB that sat in internal RAM, which the Recon's Bluetooth
// and Wi-Fi need). The Wi-Fi and BLE callbacks and the tasks touch it, never an ISR.
id_data *uavs = nullptr;                 // [MAX_UAVS]
NimBLEScan* pBLEScan = nullptr;
ODID_UAS_Data UAS_data;
unsigned long last_status = 0;
unsigned long last_heartbeat = 0;

// The board's BUZZER switch, read live (lib/oui_mesh/src/rb_buzz.h). Read once as Sky Spy started,
// it kept Sky Spy beeping after a mute, and silent after the switch went on again, until it started again.
static inline bool ssBuzzerOn() { return rb_buzz_on(); }

// Thread-safe flags for buzzer (volatile for ISR access)
volatile bool device_in_range = false;
volatile bool trigger_detection_beep = false;
volatile bool trigger_heartbeat_beep = false;
static portMUX_TYPE buzzerMux = portMUX_INITIALIZER_UNLOCKED;

// Created before setup() starts any callback that sends to it; skyspy_stop() clears the
// handle before it deletes the queue, so a sender copies it and checks it first.
static QueueHandle_t printQueue;

id_data* next_uav(uint8_t* mac) {
  for (int i = 0; i < MAX_UAVS; i++) {
    if (memcmp(uavs[i].mac, mac, 6) == 0)
      return &uavs[i];
  }
  for (int i = 0; i < MAX_UAVS; i++) {
    if (uavs[i].mac[0] == 0)
      return &uavs[i];
  }
  return &uavs[0];
}

class MyAdvertisedDeviceCallbacks : public NimBLEAdvertisedDeviceCallbacks {
public:
  void onResult(NimBLEAdvertisedDevice* device) override {
#ifdef BOARD_OUISPY_RECON
    rb_wd_nimble(device);   // the Recon's wardriver (rb_wd_nimble.h): returns at once while it is off
#endif
    int len = device->getPayloadLength();
    uint8_t* payload = device->getPayload();
#ifdef BOARD_OUISPY_RECON
    // A DroneScout bridge (rid.cpp relayRoute): its own Remote ID is no drone (no beep, no line),
    // and each drone it relays from its one address is kept under its own (the address made from
    // its ID), so their messages never run together under the bridge's
    int route = 0;
    uint8_t routed[6];
    {   // OUI-SPY Mesh: the same advert to the mesh's Remote ID decoder (rid.cpp)
      NimBLEAddress addr = device->getAddress();
      const uint8_t* le = addr.getNative();
      uint8_t be[6];
      for (int k = 0; k < 6; k++) be[k] = le[5 - k];
      if (payload) route = rb_rid_ble(payload, len, be, (int8_t)device->getRSSI(), routed);
    }
    if (route < 0) return;
#endif
    if (!payload || len < 6 + (int)sizeof(ODID_BasicID_encoded)) return;

    if (payload[1] != 0x16 || payload[2] != 0xFA ||
        payload[3] != 0xFF || payload[4] != 0x0D) return;

    uint8_t* odid = &payload[6];
    int odid_len = len - 6;

    memset(&UAS_data, 0, sizeof(UAS_data));
    if ((odid[0] & 0xF0) == (ODID_MESSAGETYPE_PACKED << 4)) {
      odid_message_process_pack(&UAS_data, odid, odid_len);
    } else {
      decodeOpenDroneID(&UAS_data, odid);
    }

    bool useful = UAS_data.BasicIDValid[0] || UAS_data.LocationValid ||
                  UAS_data.SystemValid     || UAS_data.OperatorIDValid;
    if (!useful) return;

    // a copy of the address: getNative() points into it, and the copy getAddress()
    // returned was gone at the end of the statement that took the pointer
    NimBLEAddress devAddr = device->getAddress();
    uint8_t* mac = (uint8_t*) devAddr.getNative();
    if (!mac) return;
#ifdef BOARD_OUISPY_RECON
    uint8_t relayed[6];   // a relayed drone's address, in the order getNative() gives one
    if (route > 0) {
      for (int k = 0; k < 6; k++) relayed[k] = routed[5 - k];
      mac = relayed;
    }
#endif

    id_data* UAV = next_uav(mac);
    if (memcmp(UAV->mac, mac, 6) != 0) {
      memset(UAV, 0, sizeof(*UAV));
      memcpy(UAV->mac, mac, 6);
    }
    UAV->last_seen = millis();
    UAV->rssi = device->getRSSI();

    if (UAS_data.BasicIDValid[0])
      strncpy(UAV->uav_id, (char*)UAS_data.BasicID[0].UASID, ODID_ID_SIZE);
    if (UAS_data.LocationValid) {
      UAV->lat_d        = UAS_data.Location.Latitude;
      UAV->long_d       = UAS_data.Location.Longitude;
      UAV->altitude_msl = (int)UAS_data.Location.AltitudeGeo;
      UAV->height_agl   = (int)UAS_data.Location.Height;
      UAV->speed        = (int)UAS_data.Location.SpeedHorizontal;
      UAV->heading      = (int)UAS_data.Location.Direction;
    }
    if (UAS_data.SystemValid) {
      UAV->base_lat_d  = UAS_data.System.OperatorLatitude;
      UAV->base_long_d = UAS_data.System.OperatorLongitude;
    }
    if (UAS_data.OperatorIDValid)
      strncpy(UAV->op_id, (char*)UAS_data.OperatorID.OperatorId, ODID_ID_SIZE);
    UAV->flag = 1;

    portENTER_CRITICAL_ISR(&buzzerMux);
    if (!device_in_range) {
      trigger_detection_beep = true;
      device_in_range = true;
      last_heartbeat = millis();
    }
    portEXIT_CRITICAL_ISR(&buzzerMux);

    id_data tmp = *UAV;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    if (QueueHandle_t q = printQueue) xQueueSendFromISR(q, &tmp, &xHigherPriorityTaskWoken);
    if (xHigherPriorityTaskWoken) portYIELD_FROM_ISR();
  }
};

// Dedicated non-blocking buzzer task - never delays detection
void buzzerTask(void *parameter) {
  for (;;) {
    // Check for detection beep trigger
    portENTER_CRITICAL(&buzzerMux);
    bool do_detection = trigger_detection_beep;
    if (do_detection) trigger_detection_beep = false;
    portEXIT_CRITICAL(&buzzerMux);
    
    if (do_detection) {
      Serial.println("DRONE DETECTED! Playing alert sequence");
      for (int i = 0; i < 3; i++) {
        if (ssBuzzerOn()) tone(BUZZER_PIN, DETECT_FREQ, DETECT_BEEP_DURATION);
        digitalWrite(LED_PIN, LOW);  // Turn on LED (inverted logic)
        vTaskDelay(pdMS_TO_TICKS(150)); // LED on during beep
        digitalWrite(LED_PIN, HIGH); // Turn off LED (inverted logic)
        vTaskDelay(pdMS_TO_TICKS(50)); // Short pause between beeps
      }
      Serial.println("Detection complete - drone identified!");
    }
    
    // Check for heartbeat beep trigger
    portENTER_CRITICAL(&buzzerMux);
    bool do_heartbeat = trigger_heartbeat_beep;
    if (do_heartbeat) trigger_heartbeat_beep = false;
    portEXIT_CRITICAL(&buzzerMux);
    
    if (do_heartbeat) {
      Serial.println("Heartbeat: Drone still in range");
      if (ssBuzzerOn()) tone(BUZZER_PIN, HEARTBEAT_FREQ, HEARTBEAT_DURATION);
      digitalWrite(LED_PIN, LOW);  // Turn on LED (inverted logic)
      vTaskDelay(pdMS_TO_TICKS(100));
      digitalWrite(LED_PIN, HIGH); // Turn off LED (inverted logic)
      vTaskDelay(pdMS_TO_TICKS(50));
      if (ssBuzzerOn()) tone(BUZZER_PIN, HEARTBEAT_FREQ, HEARTBEAT_DURATION);
      digitalWrite(LED_PIN, LOW);  // Turn on LED (inverted logic)
      vTaskDelay(pdMS_TO_TICKS(100));
      digitalWrite(LED_PIN, HIGH); // Turn off LED (inverted logic)
    }
    
    // Check for new beep triggers every 50ms
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void send_json_fast(const id_data *UAV) {
  char mac_str[18];
  snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
           UAV->mac[0], UAV->mac[1], UAV->mac[2],
           UAV->mac[3], UAV->mac[4], UAV->mac[5]);
  char json_msg[256];
  snprintf(json_msg, sizeof(json_msg),
    "{\"mac\":\"%s\",\"rssi\":%d,\"drone_lat\":%.6f,\"drone_long\":%.6f,\"drone_altitude\":%d,\"pilot_lat\":%.6f,\"pilot_long\":%.6f,\"basic_id\":\"%s\"}",
    mac_str, UAV->rssi, UAV->lat_d, UAV->long_d, UAV->altitude_msl,
    UAV->base_lat_d, UAV->base_long_d, UAV->uav_id);
#ifdef BOARD_OUISPY_RECON
  // USB alone, for the desktop tools that read Sky-Spy's lines (mesh-mapper): one a frame, ten
  // and more a second per drone. The phone gets the drone as RID lines (rid.cpp: every new fix,
  // with every field Remote ID sent); both on its link crowded it and drew each fix twice (six
  // decimals here, seven there), the drone stepping back and forth between them.
  rb_out_usb_line("", json_msg, strlen(json_msg));
#else
  Serial.println(json_msg);
#endif
}

// Mesh functionality removed - this is now a pure USB serial drone scanner

#ifdef BOARD_OUISPY_RECON
// The end of each 1 s scan comes back as a callback, waited for at most 3 s. The
// blocking start(1, false) waited for it with no limit, and on the Recon it may never
// come: with the C5 running the scan, its end comes from rb_scan_tick, which runs only
// while the Bluetooth console is on; and when a scan was already running, start()
// returned at once with no end to wait for. Either way this task stopped for good and
// Sky Spy heard no more BLE drones.
static volatile bool s_scanEnded;
static void scanEnded(NimBLEScanResults) { s_scanEnded = true; }
#endif

void bleScanTask(void *parameter) {
  for (;;) {
#ifdef BOARD_OUISPY_RECON
    if (pBLEScan->isScanning()) {
      // A scan is running already: Sky Spy's own, which the phone link's code restarts
      // as a continuous one after a phone connects (no other scans while Sky Spy runs:
      // the wardriver's own scan waits for a mode that scans). It feeds the same
      // callback, so let it run.
      delay(1000);
      continue;
    }
    s_scanEnded = false;
    if (pBLEScan->start(1, scanEnded, false)) {
      uint32_t t0 = millis();
      while (!s_scanEnded && millis() - t0 < 3000) delay(20);
      if (!s_scanEnded) {
        pBLEScan->stop();                  // its end never came: end it here
        delay(20);                         // a report already in the host task lands first
      }
    }
    pBLEScan->clearResults();
#else
    NimBLEScanResults foundDevices = pBLEScan->start(1, false);
    pBLEScan->clearResults();
#endif
    // No flag checking needed - BLE callback handles buzzer triggering
    delay(100);
  }
}

void wifiProcessTask(void *parameter) {
  for (;;) {
    // No-op: callback sets uavs[].flag and data, so nothing needed here
    delay(10);
  }
}

void callback(void *buffer, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  
  wifi_promiscuous_pkt_t *packet = (wifi_promiscuous_pkt_t *)buffer;
  uint8_t *payload = packet->payload;
  int length = packet->rx_ctrl.sig_len;
#ifdef BOARD_OUISPY_RECON
  rb_rid_wifi(payload, length - 4, (int8_t)packet->rx_ctrl.rssi);   // OUI-SPY Mesh Remote ID (no FCS)
#endif
  
  static const uint8_t nan_dest[6] = {0x51, 0x6f, 0x9a, 0x01, 0x00, 0x00};
  if (memcmp(nan_dest, &payload[4], 6) == 0) {
    char nan_mac[6] = {0};  // receive buffer for source MAC (library writes to this)
    if (odid_wifi_receive_message_pack_nan_action_frame(&UAS_data, nan_mac, payload, length) == 0) {
      id_data UAV;
      memset(&UAV, 0, sizeof(UAV));
      memcpy(UAV.mac, &payload[10], 6);
      UAV.rssi = packet->rx_ctrl.rssi;
      UAV.last_seen = millis();
      
      if (UAS_data.BasicIDValid[0]) {
        strncpy(UAV.uav_id, (char *)UAS_data.BasicID[0].UASID, ODID_ID_SIZE);
      }
      if (UAS_data.LocationValid) {
        UAV.lat_d = UAS_data.Location.Latitude;
        UAV.long_d = UAS_data.Location.Longitude;
        UAV.altitude_msl = (int)UAS_data.Location.AltitudeGeo;
        UAV.height_agl = (int)UAS_data.Location.Height;
        UAV.speed = (int)UAS_data.Location.SpeedHorizontal;
        UAV.heading = (int)UAS_data.Location.Direction;
      }
      if (UAS_data.SystemValid) {
        UAV.base_lat_d = UAS_data.System.OperatorLatitude;
        UAV.base_long_d = UAS_data.System.OperatorLongitude;
      }
      if (UAS_data.OperatorIDValid) {
        strncpy(UAV.op_id, (char *)UAS_data.OperatorID.OperatorId, ODID_ID_SIZE);
      }
      
      id_data* storedUAV = next_uav(UAV.mac);
      *storedUAV = UAV;
      storedUAV->flag = 1;
      
      // Trigger buzzer alert (thread-safe, non-blocking)
      portENTER_CRITICAL_ISR(&buzzerMux);
      if (!device_in_range) {
        trigger_detection_beep = true;
        device_in_range = true;
        last_heartbeat = millis();
      }
      portEXIT_CRITICAL_ISR(&buzzerMux);
      
      {
        id_data tmp = *storedUAV;
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        if (QueueHandle_t q = printQueue) xQueueSendFromISR(q, &tmp, &xHigherPriorityTaskWoken);
        if (xHigherPriorityTaskWoken) portYIELD_FROM_ISR();
      }
    }
  }
  else if (payload[0] == 0x80) {
    // Each element is checked to lie inside the frame (less its 4-byte FCS) before it is
    // read, and the pack gets the element's own length: the walk read up to 4 bytes past
    // the frame and handed the decoder the rest of the frame as the pack.
    int end = length - 4;
    int offset = 36;
    while (offset + 2 <= end) {
      int typ = payload[offset];
      int len = payload[offset + 1];
      if (offset + 2 + len > end) break;
      if ((typ == 0xdd) && len >= 5 &&
          (((payload[offset + 2] == 0x90 && payload[offset + 3] == 0x3a && payload[offset + 4] == 0xe6)) ||
           ((payload[offset + 2] == 0xfa && payload[offset + 3] == 0x0b && payload[offset + 4] == 0xbc)))) {
        int j = offset + 7;
        if (j < offset + 2 + len) {
          memset(&UAS_data, 0, sizeof(UAS_data));
          odid_message_process_pack(&UAS_data, &payload[j], offset + 2 + len - j);
          
          id_data UAV;
          memset(&UAV, 0, sizeof(UAV));
          memcpy(UAV.mac, &payload[10], 6);
          UAV.rssi = packet->rx_ctrl.rssi;
          UAV.last_seen = millis();
          
          if (UAS_data.BasicIDValid[0]) {
            strncpy(UAV.uav_id, (char *)UAS_data.BasicID[0].UASID, ODID_ID_SIZE);
          }
          if (UAS_data.LocationValid) {
            UAV.lat_d = UAS_data.Location.Latitude;
            UAV.long_d = UAS_data.Location.Longitude;
            UAV.altitude_msl = (int)UAS_data.Location.AltitudeGeo;
            UAV.height_agl = (int)UAS_data.Location.Height;
            UAV.speed = (int)UAS_data.Location.SpeedHorizontal;
            UAV.heading = (int)UAS_data.Location.Direction;
          }
          if (UAS_data.SystemValid) {
            UAV.base_lat_d = UAS_data.System.OperatorLatitude;
            UAV.base_long_d = UAS_data.System.OperatorLongitude;
          }
          if (UAS_data.OperatorIDValid) {
            strncpy(UAV.op_id, (char *)UAS_data.OperatorID.OperatorId, ODID_ID_SIZE);
          }
          
          id_data* storedUAV = next_uav(UAV.mac);
          *storedUAV = UAV;
          storedUAV->flag = 1;
          
          // Trigger buzzer alert (thread-safe, non-blocking)
          portENTER_CRITICAL_ISR(&buzzerMux);
          if (!device_in_range) {
            trigger_detection_beep = true;
            device_in_range = true;
            last_heartbeat = millis();
          }
          portEXIT_CRITICAL_ISR(&buzzerMux);
          
          {
            id_data tmp = *storedUAV;
            BaseType_t xHigherPriorityTaskWoken = pdFALSE;
            if (QueueHandle_t q = printQueue) xQueueSendFromISR(q, &tmp, &xHigherPriorityTaskWoken);
            if (xHigherPriorityTaskWoken) portYIELD_FROM_ISR();
          }
        }
      }
      offset += len + 2;
    }
  }
}

void printerTask(void *param) {
  id_data UAV;
  for (;;) {
    QueueHandle_t q = printQueue;
    if (!q) { delay(100); continue; }
    if (xQueueReceive(q, &UAV, portMAX_DELAY)) {
      send_json_fast(&UAV);
      // Mesh functionality removed - only JSON output over USB serial
    }
  }
}

void initializeSerial() {
  Serial.begin(115200);
  // Serial1 removed - no mesh functionality
}

void initializeBuzzer() {
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  Serial.printf("Buzzer initialized on GPIO3 (%s)\n", ssBuzzerOn() ? "ON" : "OFF");
}

// Close Encounters of the Third Kind - iconic 5-note motif
// D5, E5, C5, C4, G4 — played fast and punchy
void playCloseEncounters() {
  if (!ssBuzzerOn()) return;

  // The five notes with duration in ms
  struct { int freq; int dur; int gap; } notes[] = {
    { 587, 120,  30 },  // D5
    { 659, 120,  30 },  // E5
    { 523, 120,  30 },  // C5
    { 262, 120,  30 },  // C4 (octave down)
    { 392, 200,   0 },  // G4 (held slightly longer)
  };

  for (int i = 0; i < 5; i++) {
    tone(BUZZER_PIN, notes[i].freq, notes[i].dur);
    digitalWrite(LED_PIN, LOW);   // LED flash with each note
    delay(notes[i].dur);
    digitalWrite(LED_PIN, HIGH);
    noTone(BUZZER_PIN);
    if (notes[i].gap > 0) delay(notes[i].gap);
  }

  Serial.println("[SKY-SPY] *close encounters theme*");
}

void initializeLED() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH); // Turn off LED initially (inverted logic)
  Serial.println("Orange LED initialized on GPIO21 (inverted logic)");
}

void setup() {
  if (!uavs) {
    uavs = (id_data *)heap_caps_calloc(MAX_UAVS, sizeof(id_data), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!uavs) uavs = (id_data *)heap_caps_calloc(MAX_UAVS, sizeof(id_data), MALLOC_CAP_8BIT);
    if (!uavs) { Serial.println("[SKY-SPY] no memory for the drone table: not started"); return; }
  }
  memset(uavs, 0, MAX_UAVS * sizeof(id_data));   // before the callbacks below can fill it
#ifndef BOARD_OUISPY_RECON
  // Not on the Recon: it dropped the whole Recon (shell, phone link, mesh, the other
  // core's Bluetooth host) to 160 MHz until the next restart, and nothing set it back.
  setCpuFrequencyMhz(160);
#endif
  initializeSerial();
  initializeBuzzer();
  initializeLED();
  
  // Close Encounters boot melody
  playCloseEncounters();
  
  nvs_flash_init();
  
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  
  // The queue first: the callbacks below send to it from the first frame they see (a
  // frame before it existed asserted in xQueueSend on a null queue).
  if (!printQueue) printQueue = xQueueCreate(MAX_UAVS, sizeof(id_data));

  esp_wifi_set_promiscuous(true);
  esp_wifi_set_promiscuous_rx_cb(&callback);
  esp_wifi_set_channel(6, WIFI_SECOND_CHAN_NONE);
  
  // Mute benign parse-advertisement noise from the underlying BLE lib when
  // peripherals send zero-length ADV packets. Our callback already bails on
  // those; this just keeps Serial clean for JSON consumers.
  esp_log_level_set("BLEAdvertisedDevice", ESP_LOG_NONE);
  esp_log_level_set("NimBLEAdvertisedDevice", ESP_LOG_NONE);

  NimBLEDevice::init("DroneID");
  pBLEScan = NimBLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new MyAdvertisedDeviceCallbacks());
  pBLEScan->setActiveScan(true);
#ifdef BOARD_OUISPY_RECON
  // No stored results: the callback decodes each advert as it comes and nothing reads
  // what a scan returns; a continuous scan (above) would otherwise keep every address.
  pBLEScan->setMaxResults(0);
#endif

  // Stacks sized to what they use: on the Recon the phone link's Bluetooth
  // connection needs internal RAM, and 30 KB of stacks here (one of them a
  // no-op task) left it "Malloc failed" on every connect.
  xTaskCreatePinnedToCore(bleScanTask, "BLEScanTask", 4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(printerTask, "PrinterTask", 6144, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(buzzerTask, "BuzzerTask", 4096, NULL, 1, NULL, 1);
}

void loop() {
  if (!uavs) return;                       // setup() found no memory and started nothing
  unsigned long current_millis = millis();

  // Status message every 60 seconds
  if ((current_millis - last_status) > 60000UL) {
    Serial.println("{\"status\":\"scanning\"}");
    last_status = current_millis;
  }
  
  // Handle heartbeat pulse if drone is in range (thread-safe)
  portENTER_CRITICAL(&buzzerMux);
  bool in_range = device_in_range;
  portEXIT_CRITICAL(&buzzerMux);
  
  if (in_range) {
    // Check if 5 seconds have passed since last heartbeat
    if (current_millis - last_heartbeat >= 5000) {
      portENTER_CRITICAL(&buzzerMux);
      trigger_heartbeat_beep = true;
      portEXIT_CRITICAL(&buzzerMux);
      last_heartbeat = current_millis;
    }
    
    // Check if drone has gone out of range (no detection for 7 seconds)
    bool drone_still_detected = false;
    for (int i = 0; i < MAX_UAVS; i++) {
      if (uavs[i].mac[0] != 0 && (current_millis - uavs[i].last_seen) < 7000) {
        drone_still_detected = true;
        break;
      }
    }
    
    if (!drone_still_detected) {
      Serial.println("Drone out of range - stopping heartbeat");
      portENTER_CRITICAL(&buzzerMux);
      device_in_range = false;
      portEXIT_CRITICAL(&buzzerMux);
    }
  }
}
