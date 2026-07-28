#pragma once

#include "user/WifiSettings.h"
#include "user/Settings.h"
#include "runtime_variables.hpp"

#include "version.h"

#include <ArduinoBLE.h>
#include <WiFi.h>
#include <WiFiUdp.h>

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
//
// Host link.
//
// Two transports, picked automatically at startup:
//   * UDP multicast (default) — the device sends on 239.255.0.1:4000 and
//     listens for commands on 239.255.0.1:4001. Any host on the LAN can join,
//     which is what the Processing logger does. Needs multicast on the network.
//   * TCP — used when the WiFi credentials arrived over BLE, i.e. when the
//     phone app provisioned the device and already knows its address.
//
// BLE is only alive during setup: it advertises a single characteristic that
// accepts "SSID"PASSWORD, then replies with the address the device got.
//
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

BLEService configService("12345678-1234-5678-1234-56789abcdef0");
BLECharacteristic wifiChar("abcdefab-1234-5678-1234-56789abcdef0", BLEWrite | BLERead, 100);

bool bleActive = false;
bool useTCP = false;
const int tcpServerPort = 9334;
WiFiServer tcpServer(tcpServerPort);
WiFiClient tcpClient;

WiFiUDP udp;                                 // Outgoing events and spectrum data
WiFiUDP read_udp;                            // Incoming control codes
IPAddress multicastAddress(239, 255, 0, 1);
unsigned int multicastPort = 4000;
unsigned int multicastReadPort = 4001;

// Defined in logic.hpp, which is included after this header.
extern void trigger_alarm();
extern void warning_beep();
extern void alarm_stopped_confirmed();
extern void vibrate(unsigned int duration_ms);
static void button_short_press(bool pressed, bool released);

extern bool do_not_alarm;
extern bool do_not_beep;


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Outgoing
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

void send_tcp_bytes(const uint8_t* data, size_t len) {
  if (tcpClient && tcpClient.connected()) {
    tcpClient.write(data, len);
  }
}

void send_udp_bytes(const uint8_t* data, size_t len) {
  udp.beginPacket(multicastAddress, multicastPort);
  udp.write(data, len);
  udp.endPacket();
}

void send_bytes(const uint8_t* data, size_t len) {
  if (useTCP) {
    send_tcp_bytes(data, len);
  } else {
    send_udp_bytes(data, len);
  }
}

// Ships a full batch of classifications. The host recognises the packet by its
// length being a multiple of sizeof(data_element).
void send_elements_batch(data_element* d) {
  send_bytes((uint8_t*)d, sizeof(data_element) * elements_size);
}

// Tells the host how to interpret the spectrum packets. Recognised by its
// 4-byte length.
void send_parameters_udp() {
  uint8_t payload[4];

  payload[0] = lowByte(samplingFrequency);
  payload[1] = highByte(samplingFrequency);
  payload[2] = lowByte(samples);
  payload[3] = highByte(samples);

  send_bytes(payload, sizeof(payload));
}

// Live SVM score plus the threshold it was compared against, so the app can
// show both while the user drags the threshold slider. 11 bytes: 1 + 4 + 1 + 4 + 1.
void send_evaluation_result(float result, bool classification) {
  uint8_t payload[11];

  payload[0] = EVALUATION_RESULT;

  memcpy(payload + 1, &result, 4);  // float
  payload[5] = classification;

  memcpy(payload + 6, &classification_threshold, 4);  // int
  payload[10] = classification;

  send_bytes(payload, sizeof(payload));
}

void send_event(uint8_t event) {
  send_bytes(&event, 1);
}

// Counter that wraps every 256 spectrum frames, at which point the sampling
// parameters are repeated. Late-joining hosts pick up the format on their own.
uint8_t cc = 200;
void send_to_udp() {
  if (++cc == 0)
    send_parameters_udp();

  send_bytes((uint8_t*)(vReal), network_send_bytes);
}

void send_version() {
  uint8_t payload[3];
  payload[0] = CHECK_VERSION;
  payload[1] = lowByte(VersionIncremental);
  payload[2] = highByte(VersionIncremental);

  send_bytes(payload, sizeof(payload));
}

// Current state of the two output devices, so the app can render its switches.
void send_output_settings() {
  uint8_t payload[3];
  payload[0] = OUTPUT_SETTINGS_RESPONSE;
  payload[1] = buzzer_enabled ? 1 : 0;
  payload[2] = vibration_enabled ? 1 : 0;

  send_bytes(payload, sizeof(payload));
}


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// Incoming
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// Commands are dispatched on their length: 1 byte for a plain code, 2 bytes for
// a code plus a boolean, 3 bytes for a code plus a 16-bit value.
void received_packet(char* packetBuffer, int len) {
  Serial.print("Read ");
  Serial.print((int)len);
  Serial.print(": ");
  Serial.println((int)packetBuffer[0]);

  if (len == 1) {
    switch (packetBuffer[0]) {
      case BEEP:
        warning_beep();
        break;

      case ALARM_START:
        trigger_alarm();
        // Acknowledge the trigger, since it is the one command we cannot afford
        // to lose on an unreliable transport.
        send_event(UDP_ALARM_CONFIRMED);
        break;

      case USING_ANDROID:
        if (!is_using_android) {
          tone(BUZZER, Notes::E6, Notes::DottedEighth / 2);
          send_event(USING_ANDROID);
        }
        is_using_android = true;
        break;

      case UDP_ALARM_CONFIRMED:
        need_alarm_confirmation = false;
        break;

      case BUTTON_PRESS:
        button_short_press(true, false);
        break;

      case DO_NOT_BEEP_ARDUINO:
        do_not_beep_if_android = true;
        break;

      case DO_NOT_BEEP:
        do_not_beep = true;
        send_event(DO_NOT_BEEP);
        break;

      case DO_NOT_ALARM:
        do_not_alarm = true;
        send_event(DO_NOT_ALARM);
        break;

      case ALARM_ARDUINO_EVEN_WITH_ANDROID:
        if (!alarm_even_with_android) {
          tone(BUZZER, Notes::C6, Notes::DottedEighth / 4);
          delay(50);
          tone(BUZZER, Notes::D6, Notes::DottedEighth / 4);
          delay(50);
          tone(BUZZER, Notes::E6, Notes::DottedEighth / 4);
          delay(50);
          tone(BUZZER, Notes::F6, Notes::DottedEighth / 4);
        }
        alarm_even_with_android = true;
        break;

      case CHECK_VERSION:
        send_version();
        break;

      case CONFIRM_ANDROID_ALARM_STOPPED:
        alarm_stopped_confirmed();
        break;

      case GET_OUTPUT_SETTINGS:
        send_output_settings();
        break;
    }
  }

  if (len == 2) {
    switch (packetBuffer[0]) {
      case SET_BUZZER_ENABLED:
        buzzer_enabled = (packetBuffer[1] != 0);
        send_output_settings();  // Confirm back to the host
        // Confirm on whichever output is still available.
        if (buzzer_enabled) {
          tone(BUZZER, Notes::E6, 50);
        } else if (vibration_enabled) {
          vibrate(Vibration::ButtonFeedback);
        }
        break;

      case SET_VIBRATION_ENABLED:
        vibration_enabled = (packetBuffer[1] != 0);
        send_output_settings();  // Confirm back to the host
        if (buzzer_enabled) {
          tone(BUZZER, vibration_enabled ? Notes::G6 : Notes::C6, 50);
        }
        break;
    }
  }

  if (len == 3) {
    if (packetBuffer[0] == SET_EVALUATION_THRESHOLD) {
      classification_threshold = (uint8_t)packetBuffer[1] | ((uint8_t)packetBuffer[2] << 8);
    }
  }
}

void setup_wifi() {
  // Advertise the BLE provisioning characteristic while we try the stored
  // credentials, so the phone can hand over a different network at any point.
  BLE.begin();

  configService.addCharacteristic(wifiChar);
  // Advertised name kept as-is: the companion phone app scans for this exact
  // string, so it is a wire identifier rather than a display label.
  BLE.setLocalName("BruxismDetector");
  BLE.setAdvertisedService(configService);
  BLE.addService(configService);
  BLE.advertise();
  bleActive = true;

  bool connection_comes_from_BLE = false;

  WiFi.begin(ssid, password);
  uint8_t count = 1;

  while (WiFi.status() != WL_CONNECTED) {
    delay(100);
    BLE.poll();

    if (wifiChar.written()) {
      // Payload format: SSID, a double quote as separator, then the password.
      String config = String((const char*)wifiChar.value());

      int sep = config.indexOf('\"');

      Serial.print("Received from BLE: ");
      Serial.println(config);

      if (sep > 0) {
        String newSSID = config.substring(0, sep);
        String newPASS = config.substring(sep + 1);

        connection_comes_from_BLE = true;

        WiFi.disconnect();
        WiFi.begin(newSSID.c_str(), newPASS.c_str());
        count = 1;
        Serial.println("Received new WiFi credentials via BLE");
      }
    }

    // count is a uint8_t, so it wraps after 255 attempts: about 25 seconds
    // without a connection triggers a reboot and a clean retry.
    if (count++ == 0) {
      NVIC_SystemReset();
    }
  }

  if (connection_comes_from_BLE) {
    useTCP = true;  // The phone provisioned us, so it can reach us directly

    // Wait for DHCP to hand out an address
    IPAddress ip;
    do {
      delay(10);
      ip = WiFi.localIP();
    } while (ip[0] == 0);

    char ipStr[16];  // 15 characters for IPv4 + terminator
    snprintf(ipStr, sizeof(ipStr), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);

    // Report the address back over BLE before shutting the radio down
    wifiChar.writeValue(ipStr);
    delay(500);
  }

  // BLE and WiFi share one radio; keeping both up costs throughput we need for
  // the spectrum stream, so BLE is torn down once provisioning is settled.
  if (bleActive) {
    BLE.stopAdvertise();
    BLE.disconnect();
    BLE.end();
    bleActive = false;
  }

  if (useTCP) {
    tcpServer.begin();
  } else {
    udp.beginMulticast(multicastAddress, multicastPort);
    read_udp.beginMulticast(multicastAddress, multicastReadPort);
  }
}

inline void loop_wifi() {
  char packetBuffer[255];

  if (useTCP) {
    // Accept a new connection if the previous host went away
    if (!tcpClient || !tcpClient.connected()) {
      tcpClient = tcpServer.available();
    }

    if (tcpClient && tcpClient.connected() && tcpClient.available()) {
      int len = tcpClient.read((uint8_t*)packetBuffer, sizeof(packetBuffer) - 1);
      if (len > 0) {
        received_packet(packetBuffer, len);
      }
    }

  } else {
    int packetSize = read_udp.parsePacket();
    if (packetSize) {
      int len = read_udp.read(packetBuffer, sizeof(packetBuffer) - 1);
      if (len > 0) {
        received_packet(packetBuffer, len);
      }
    }
  }
}
