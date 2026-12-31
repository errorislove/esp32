/*
  ESP32 DevKit V1 (38-pin) + Firebase Realtime Database
  IMPORTANT:
  1. Enter your Wi-Fi, Firebase Web API key, and RTDB URL below.
  2. Enable Anonymous sign-in in Firebase Authentication.
  3. Configure Realtime Database rules as described in the setup notes.
*/

#include <WiFi.h>
#include <EEPROM.h>
#include <Firebase_ESP_Client.h>
#include <AceButton.h>

using namespace ace_button;


const char* WIFI_SSID     = "WIFI NAME";
const char* WIFI_PASSWORD = "WIFI PASSWORD";

#define FIREBASE_API_KEY  "FIREBASE_API_KEY"
#define DATABASE_URL     "REALTIME_DATABASE_URL"


const char* DATABASE_ROOT = "/Bed_Room_Node";


const uint8_t MAX_RELAYS   = 8;
const uint8_t TOTAL_RELAYS = 4;

const bool RELAY_ACTIVE_LOW   = true;
const bool USE_LATCHED_SWITCH = false;
const bool ENABLE_EEPROM      = true;

#define EEPROM_SIZE 32

const char* deviceName[MAX_RELAYS] = {
  "Room Light",
  "Room Fan",
  "Room Cooler",
  "Room Woofer",
  "Relay 5",
  "Relay 6",
  "Relay 7",
  "Relay 8"
};


const uint8_t relayPin[MAX_RELAYS]  = {26, 27, 25, 33, 23, 22, 21, 19};
const uint8_t switchPin[MAX_RELAYS] = {13, 14, 32, 16, 17, 18, 5, 4};

const uint8_t wifiLed = 2;


const unsigned long FIREBASE_POLL_INTERVAL = 1000;


FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

bool relayState[MAX_RELAYS] = {false};
bool firebaseReady = false;

unsigned long lastFirebasePoll = 0;
unsigned long lastWiFiAttempt = 0;

ButtonConfig buttonConfig[MAX_RELAYS];

AceButton button1(&buttonConfig[0]);
AceButton button2(&buttonConfig[1]);
AceButton button3(&buttonConfig[2]);
AceButton button4(&buttonConfig[3]);
AceButton button5(&buttonConfig[4]);
AceButton button6(&buttonConfig[5]);
AceButton button7(&buttonConfig[6]);
AceButton button8(&buttonConfig[7]);

AceButton* buttons[MAX_RELAYS] = {
  &button1, &button2, &button3, &button4,
  &button5, &button6, &button7, &button8
};


void buttonEvent(AceButton* button, uint8_t eventType, uint8_t buttonState);
void setRelay(uint8_t relay, bool state, bool saveToEEPROM = true, bool syncCloud = true);
void initializeGPIO();
void initializeButtons();
void restoreRelayStates();
void connectWiFi();
void initializeFirebase();
void pollFirebase();
void writeRelayToFirebase(uint8_t relay, bool state);
String relayPath(uint8_t relay);
void printConfiguration();


void writeEEPROM(uint8_t address, bool state) {
  if (!ENABLE_EEPROM) return;

  if (EEPROM.read(address) != (uint8_t)state) {
    EEPROM.write(address, state ? 1 : 0);
    EEPROM.commit();
  }
}

bool readEEPROM(uint8_t address) {
  if (!ENABLE_EEPROM) return false;
  return EEPROM.read(address) == 1;
}


void setRelay(uint8_t relay, bool state, bool saveToEEPROM, bool syncCloud) {
  if (relay >= TOTAL_RELAYS) return;

  relayState[relay] = state;


  digitalWrite(relayPin[relay], RELAY_ACTIVE_LOW ? !state : state);

  if (saveToEEPROM) {
    writeEEPROM(relay, state);
  }

  Serial.printf("%s -> %s\n", deviceName[relay], state ? "ON" : "OFF");

  if (syncCloud && Firebase.ready() && WiFi.status() == WL_CONNECTED) {
    writeRelayToFirebase(relay, state);
  }
}

void restoreRelayStates() {
  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    bool savedState = ENABLE_EEPROM ? readEEPROM(i) : false;
    setRelay(i, savedState, false, false);
  }
}


void initializeGPIO() {

  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    digitalWrite(relayPin[i], RELAY_ACTIVE_LOW ? HIGH : LOW);
    pinMode(relayPin[i], OUTPUT);
  }

  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    pinMode(switchPin[i], INPUT_PULLUP);
  }

  pinMode(wifiLed, OUTPUT);
  digitalWrite(wifiLed, LOW);
}


void initializeButtons() {
  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    buttonConfig[i].setEventHandler(buttonEvent);
    buttonConfig[i].setDebounceDelay(30);
    buttonConfig[i].setClickDelay(200);
    buttons[i]->init(switchPin[i]);
  }
}

void buttonEvent(AceButton* button, uint8_t eventType, uint8_t buttonState) {
  uint8_t relay = 255;

  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    if (button == buttons[i]) {
      relay = i;
      break;
    }
  }

  if (relay == 255) return;

  bool newState;

  if (USE_LATCHED_SWITCH) {
    if (eventType == AceButton::kEventPressed) {
      newState = true;
    } else if (eventType == AceButton::kEventReleased) {
      newState = false;
    } else {
      return;
    }
  } else {
    if (eventType != AceButton::kEventReleased) return;
    newState = !relayState[relay];
  }

  setRelay(relay, newState, true, true);
}


void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Connecting to Wi-Fi");

  unsigned long startAttempt = millis();

  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 20000) {
    delay(300);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(wifiLed, HIGH);
    Serial.println("\nWi-Fi connected.");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
  } else {
    digitalWrite(wifiLed, LOW);
    Serial.println("\nWi-Fi connection timed out. Will retry in loop.");
  }
}


String relayPath(uint8_t relay) {
  return String(DATABASE_ROOT) + "/relays/relay" + String(relay + 1);
}

void initializeFirebase() {
  config.api_key = FIREBASE_API_KEY;
  config.database_url = DATABASE_URL;

  if (Firebase.signUp(&config, &auth, "", "")) {
    Serial.println("Firebase anonymous sign-up successful.");
  } else {
    Serial.printf("Firebase sign-up message: %s\n",
                  config.signer.signupError.message.c_str());
  }

  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  Serial.println("Firebase client initialized.");
}

void writeRelayToFirebase(uint8_t relay, bool state) {
  if (relay >= TOTAL_RELAYS || !Firebase.ready()) return;

  String path = relayPath(relay);

  if (Firebase.RTDB.setBool(&fbdo, path.c_str(), state)) {
    Serial.printf("Firebase updated: %s = %s\n",
                  path.c_str(), state ? "true" : "false");
  } else {
    Serial.printf("Firebase write failed: %s\n",
                  fbdo.errorReason().c_str());
  }
}

void pollFirebase() {
  if (!Firebase.ready() || WiFi.status() != WL_CONNECTED) return;

  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    String path = relayPath(i);

    if (Firebase.RTDB.getBool(&fbdo, path.c_str())) {
      bool cloudState = fbdo.boolData();

      if (cloudState != relayState[i]) {
        Serial.printf("Firebase command: %s -> %s\n",
                      deviceName[i], cloudState ? "ON" : "OFF");
        setRelay(i, cloudState, true, false);
      }
    } else {
   
      if (fbdo.httpCode() == 404 || fbdo.errorReason() == "path not exist") {
        Serial.printf("Path missing. Initializing %s in Firebase...\n", path.c_str());
        writeRelayToFirebase(i, relayState[i]);
      } else {
        Serial.printf("Firebase read failed for %s: %s\n",
                      path.c_str(), fbdo.errorReason().c_str());
      }
    }

    delay(20);
  }
}



void printConfiguration() {
  Serial.println();
  Serial.println("================================");
  Serial.println("ESP32 Firebase Home Automation");
  Serial.println("================================");
  Serial.printf("Total relays : %u\n", TOTAL_RELAYS);
  Serial.printf("EEPROM       : %s\n", ENABLE_EEPROM ? "Enabled" : "Disabled");
  Serial.printf("Relay logic  : %s\n", RELAY_ACTIVE_LOW ? "Active LOW" : "Active HIGH");
  Serial.printf("Switch type  : %s\n", USE_LATCHED_SWITCH ? "Latched" : "Push Button");

  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    Serial.printf("Relay %u: GPIO %u | Button GPIO %u | %s\n",
                  i + 1, relayPin[i], switchPin[i], deviceName[i]);
  }

  Serial.println("================================");
  Serial.println();
}


void setup() {
  Serial.begin(115200);
  delay(300);

  if (ENABLE_EEPROM) {
    EEPROM.begin(EEPROM_SIZE);
  }

  printConfiguration();

  initializeGPIO();
  restoreRelayStates();
  initializeButtons();

  connectWiFi();

  if (WiFi.status() == WL_CONNECTED) {
    initializeFirebase();
  }

  Serial.println("Hardware initialized.");
}


void loop() {

  for (uint8_t i = 0; i < TOTAL_RELAYS; i++) {
    buttons[i]->check();
  }


  if (WiFi.status() != WL_CONNECTED &&
      millis() - lastWiFiAttempt >= 10000) {
    lastWiFiAttempt = millis();
    Serial.println("Retrying Wi-Fi...");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    digitalWrite(wifiLed, LOW);
  }

  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(wifiLed, HIGH);

    if (millis() - lastFirebasePoll >= FIREBASE_POLL_INTERVAL) {
      lastFirebasePoll = millis();
      pollFirebase();
    }
  } else {
    digitalWrite(wifiLed, LOW);
  }

  delay(5);
}
