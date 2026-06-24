#include "RTClib.h"
#include <Adafruit_ADS1X15.h>
#include <DHT.h>
#include <HTTPClient.h>
#include <LiquidCrystal_I2C.h>
#include <SD.h>
#include <SPI.h>
#include <SensirionI2cScd4x.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Wire.h>

// DEBUG
#define DEBUG 1
#if DEBUG
#define DBG(x) Serial.println(x)
#else
#define DBG(x)
#endif

// Wifi Setup
const char *ssid = "CaPT";
const char *password = "spontanuhuy";
String serverName = "https://script.google.com/macros/s/"
                    "AKfycbx8Vs0O9Ln98WIJi035loRK4nEmQHNjq6jv8NXAdb1YF8gIwIZ9Wq"
                    "qK4RY4PBFCJEtB/exec";

// Sensor & I2C
Adafruit_ADS1115 ads;
SensirionI2cScd4x scd4x;
LiquidCrystal_I2C lcd(0x27, 16, 2);
RTC_DS3231 rtc;

// DHT22 Pin
#define DHTPIN 4
#define DHTTYPE DHT22
DHT dht(DHTPIN, DHTTYPE);

// Pin SD Card
#define SD_CS_PIN 5

// Konstanta Perhitungan
const float m = 5.0; // massa sampel cabai (kg)
const float Pmac = 31960.0; // volume chamber (cm^3)
const float V_sampel = 6715.83; // volume sampel cabai (cm^3)
const float Vf = Pmac - V_sampel; // Free volume

// Pin Actuator
#define MIST_PIN 26
#define BUZZ_PIN 33

// Histeresis RH
#define RH_ON 78.0
#define RH_OFF 82.0
bool mistState = false;

// Early Warning System
uint8_t alertStatus = 0; // 0:Normal, 1:Warning, 2:Danger, 3:Critical
uint8_t prevAlertStatus = 0;
uint8_t beepsRemaining = 0;
unsigned long lastBuzz = 0;
bool buzzState = false;

// MQ-3 Setup
#define MQ3_CH 1
#define RL_MQ3 10.0
float R0_MQ3 = 1.235; // Kalibrasi R0
float ethanol_ppm = 0;
float mq3_rs = 0;

// Sensor O2 OOM202
const float target_Ref_O2 = 20.40;
float o2_baseline_mV = 14.109;

// Variable Global
float O2_t1 = 0, O2_t2 = 0;
float CO2_t1 = 0, CO2_t2 = 0;
float RO2, RCO2, RQ;
float temperature = 0, humidity = 0;
uint16_t co2_ppm_val = 0;

// Timer Interval
unsigned long lastSensorRead = 0;
const unsigned long sensorInterval = 60000; // 1 menit
unsigned long lastDataLog = 0;
const unsigned long logInterval = 600000; // 10 menit
unsigned long lastLCD = 0;
const unsigned long lcdInterval = 3000;
uint8_t lcdPage = 0;

// Setup Awal
void setup() {
  Serial.begin(115200);
  Wire.begin();
  Wire.setClock(100000);

  pinMode(MIST_PIN, OUTPUT);
  digitalWrite(MIST_PIN, LOW);

  pinMode(BUZZ_PIN, OUTPUT);
  digitalWrite(BUZZ_PIN, LOW);

  delay(2000);

  WiFi.begin(ssid, password);
  DBG("Connecting WiFi...");
  int wifi_attempts = 0;
  while (WiFi.status() != WL_CONNECTED && wifi_attempts < 20) {
    delay(500);
    Serial.print(".");
    wifi_attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    DBG("\nWiFi connected");
  } else {
    DBG("\nWiFi Offline");
  }

  ads.begin();

  scd4x.begin(Wire, 0x62);
  scd4x.stopPeriodicMeasurement();
  delay(500);
  scd4x.startPeriodicMeasurement();

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("Respiration");
  lcd.setCursor(0, 1);
  lcd.print("System Ready");

  dht.begin();

  // Init RTC
  if (!rtc.begin()) {
    Serial.println("RTC tidak aktif!");
  } else if (rtc.lostPower()) {
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }

  // Init SD Card
  Serial.print("Init SD Card... ");
  if (!SD.begin(SD_CS_PIN, SPI, 4000000)) {
    Serial.println("Gagal!");
  } else {
    Serial.println("Berhasil!");
    File dataFile = SD.open("/cabai_2.csv", FILE_APPEND);
    if (dataFile) {
      if (dataFile.size() == 0) {
        dataFile.println("sep=;");
        dataFile.println("Timestamp;Suhu_C;Kelembaban_RH;Ethanol_ppm;CO2_ppm;O2_ppm;O2_percent;CO2_percent;RQ;Mist_Status;Alert_Status");
      }
      dataFile.close();
    }
  }

  Serial.println("Ketik 'cal' untuk kalibrasi");

  // Tunggu SCD40 siap
  bool ready = false;
  unsigned long startScd = millis();
  while (!ready && millis() - startScd < 15000) {
    uint16_t err = scd4x.getDataReadyStatus(ready);
    delay(500);
  }

  bacaSemuaSensor();

  O2_t1 = O2_t2;
  CO2_t1 = CO2_t2;

  RQ = 0;
  Serial.println("Mulai data T=0...");
  simpanKeSDCard();
  kirimKeSpreadsheet();

  lastSensorRead = millis();
  lastDataLog = millis();
}

// Main Loop
void loop() {
  // Reconnect Wifi jika putus
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect();
    WiFi.reconnect();
    unsigned long startM = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startM < 3000) {
      delay(500);
    }
  }

  // Kalibrasi via Serial
  if (Serial.available()) {
    String command = Serial.readStringUntil('\n');
    command.trim();

    if (command.equalsIgnoreCase("cal")) {
      calibrate_OOM202();
    }
  }

  updateLCD();
  updateBuzzer();

  if (millis() - lastSensorRead >= sensorInterval) {
    lastSensorRead = millis();
    bacaSemuaSensor();
  }

  if (millis() - lastDataLog >= logInterval) {
    hitungRQDanLog();
  }
}

// Baca Sensor
void bacaSemuaSensor() {
  bool isDataReady = false;
  uint16_t error = scd4x.getDataReadyStatus(isDataReady);

  if (error == 0 && isDataReady) {
    error = scd4x.readMeasurement(co2_ppm_val, temperature, humidity);
  } else {
    Serial.println("SCD40 error/belum siap");
  }

  // Baca DHT22
  float dht_h = dht.readHumidity();
  float dht_t = dht.readTemperature();

  if (!isnan(dht_h) && !isnan(dht_t)) {
    temperature = dht_t;
    humidity = dht_h;
  }

  CO2_t2 = co2_ppm_val / 10000.0;

  // Baca O2 OOM202
  float avg_mV = getStableOOM202_mV(100, 20);
  O2_t2 = (avg_mV / o2_baseline_mV) * target_Ref_O2;

  // Baca MQ-3
  ads.setGain(GAIN_ONE);
  int16_t adc_mq3 = ads.readADC_SingleEnded(MQ3_CH);
  float vout = ads.computeVolts(adc_mq3);
  if (vout < 0.01) vout = 0.01;

  mq3_rs = (5.0 - vout) * RL_MQ3 / vout;
  float ratio = mq3_rs / R0_MQ3;
  ethanol_ppm = pow(10, (log10(ratio) - 0.3) / -0.77) * 100.0;

  if (ethanol_ppm < 1.0) {
    ethanol_ppm = 0.0;
  }

  // Kontrol Mist
  if (!mistState && humidity <= RH_ON) {
    mistState = true;
    digitalWrite(MIST_PIN, HIGH);
  }
  if (mistState && humidity >= RH_OFF) {
    mistState = false;
    digitalWrite(MIST_PIN, LOW);
  }

  // Early Warning System
  uint8_t sRQ = 0;
  if (RQ >= 2.0) sRQ = 3;
  else if (RQ > 1.8) sRQ = 2;
  else if (RQ > 1.5) sRQ = 1;

  uint8_t sEtOH = 0;
  if (ethanol_ppm > 1000) sEtOH = 3;
  else if (ethanol_ppm > 600) sEtOH = 2;
  else if (ethanol_ppm > 300) sEtOH = 1;

  prevAlertStatus = alertStatus;
  alertStatus = sRQ > sEtOH ? sRQ : sEtOH;

  if (alertStatus != prevAlertStatus) {
    if (alertStatus == 1) beepsRemaining = 1;
    else if (alertStatus == 2) beepsRemaining = 3;
    else if (alertStatus == 3) beepsRemaining = 5;
    else if (alertStatus == 0) beepsRemaining = 0;
  }

#if DEBUG
  Serial.print("O2: "); Serial.println(O2_t2, 2);
  Serial.print("CO2: "); Serial.println(CO2_t2, 3);
  Serial.print("MQ3: "); Serial.println(ethanol_ppm, 1);
  Serial.print("Suhu: "); Serial.println(temperature, 1);
  Serial.print("RH: "); Serial.println(humidity, 1);
#endif
}

// Hitung RQ dan Simpan Data
void hitungRQDanLog() {
  unsigned long currentMillis = millis();
  float dt = (currentMillis - lastDataLog) / 3600000.0;
  lastDataLog = currentMillis;
  
  RO2 = ((O2_t1 - O2_t2) * Vf) / (100 * m * dt);
  RCO2 = ((CO2_t2 - CO2_t1) * Vf) / (100 * m * dt);
  RQ = (RO2 > 0) ? (RCO2 / RO2) : 0;

  O2_t1 = O2_t2;
  CO2_t1 = CO2_t2;

  simpanKeSDCard();
  kirimKeSpreadsheet();
}

// Update status buzzer
void updateBuzzer() {
  if (beepsRemaining == 0) {
    if (buzzState) {
      digitalWrite(BUZZ_PIN, LOW);
      buzzState = false;
    }
    return;
  }

  unsigned long currentMillis = millis();
  unsigned long onTime = 200;
  unsigned long offTime = 200;

  if (buzzState) {
    if (currentMillis - lastBuzz >= onTime) {
      buzzState = false;
      lastBuzz = currentMillis;
      digitalWrite(BUZZ_PIN, LOW);
      beepsRemaining--;
    }
  } else {
    if (currentMillis - lastBuzz >= offTime) {
      buzzState = true;
      lastBuzz = currentMillis;
      digitalWrite(BUZZ_PIN, HIGH);
    }
  }
}

// Tampilan LCD
void updateLCD() {
  if (millis() - lastLCD < lcdInterval)
    return;
  lastLCD = millis();

  DateTime now = rtc.now();
  String strJam = (now.hour() < 10 ? "0" : "") + String(now.hour());
  String strMenit = (now.minute() < 10 ? "0" : "") + String(now.minute());
  String strDetik = (now.second() < 10 ? "0" : "") + String(now.second());
  String strWaktu = strJam + ":" + strMenit + ":" + strDetik;

  lcd.clear();
  switch (lcdPage) {
  case 0:
    lcd.setCursor(0, 0);
    lcd.print("RQ:");
    lcd.print(RQ, 2);
    lcd.setCursor(0, 1);
    lcd.print("Jam: ");
    lcd.print(strWaktu);
    break;
  case 1:
    lcd.setCursor(0, 0);
    lcd.print("O2:");
    lcd.print(O2_t2, 1);
    lcd.print("%");
    lcd.setCursor(0, 1);
    lcd.print("CO2:");
    lcd.print(CO2_t2, 2);
    lcd.print("%");
    break;
  case 2:
    lcd.setCursor(0, 0);
    lcd.print("EtOH:");
    lcd.print(ethanol_ppm, 0);
    lcd.print("ppm");
    lcd.setCursor(0, 1);
    lcd.print("RH:");
    lcd.print(humidity, 0);
    lcd.print("% ");
    lcd.print(mistState ? "ON" : "OFF");
    break;
  }
  lcdPage++;
  if (lcdPage > 2)
    lcdPage = 0;
}

// Simpan data ke SD Card
void simpanKeSDCard() {
  DateTime now = rtc.now();

  String strJam = (now.hour() < 10 ? "0" : "") + String(now.hour());
  String strMenit = (now.minute() < 10 ? "0" : "") + String(now.minute());
  String strDetik = (now.second() < 10 ? "0" : "") + String(now.second());
  String strWaktu = strJam + ":" + strMenit + ":" + strDetik;

  String strHari = (now.day() < 10 ? "0" : "") + String(now.day());
  String strBulan = (now.month() < 10 ? "0" : "") + String(now.month());
  String strTimestamp = strHari + "/" + strBulan + "/" + String(now.year()) + " " + strWaktu;

  float o2_ppm_calc = O2_t2 * 10000.0;
  float co2_percent = co2_ppm_val / 10000.0;

  String statusStr = "Normal";
  if (alertStatus == 1) statusStr = "Warning";
  else if (alertStatus == 2) statusStr = "Danger";
  else if (alertStatus == 3) statusStr = "Critical";

  String dataLog = strTimestamp + ";" + String(temperature, 1) + ";" +
                   String(humidity, 0) + ";" + String(ethanol_ppm, 1) + ";" +
                   String(co2_ppm_val) + ";" + String(o2_ppm_calc, 0) + ";" +
                   String(O2_t2, 2) + ";" + String(co2_percent, 3) + ";" +
                   String(RQ, 2) + ";" + String(mistState ? "ON" : "OFF") +
                   ";" + statusStr;

  File dataFile = SD.open("/cabai_2.csv", FILE_APPEND);
  if (dataFile) {
    dataFile.println(dataLog);
    dataFile.close();
    Serial.println("SD Card OK: " + dataLog);
  } else {
    Serial.println("SD Card Error, retrying...");
    SD.end(); 
    delay(100);
    if (SD.begin(SD_CS_PIN, SPI, 4000000)) {
      File retryFile = SD.open("/cabai_2.csv", FILE_APPEND);
      if (retryFile) {
        retryFile.println(dataLog);
        retryFile.close();
        Serial.println("SD Card OK (after remount)");
      } else {
        Serial.println("SD Card tetap gagal");
      }
    } else {
      Serial.println("Remount gagal");
    }
  }
}

// Kirim data ke Google Sheets
void kirimKeSpreadsheet() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wifi Offline, skip spreadsheet");
    return;
  }

  float o2_ppm_calc = O2_t2 * 10000.0;
  float co2_percent = co2_ppm_val / 10000.0;

  String statusStr = "Normal";
  if (alertStatus == 1) statusStr = "Warning";
  else if (alertStatus == 2) statusStr = "Danger";
  else if (alertStatus == 3) statusStr = "Critical";

  String url;
  url.reserve(250); 
  url = serverName + "?suhu=" + String(temperature, 1) +
        "&hum=" + String(humidity, 0) + "&ethanol=" + String(ethanol_ppm, 1) +
        "&co2=" + String(co2_ppm_val) + "&o2ppm=" + String(o2_ppm_calc, 0) +
        "&o2p=" + String(O2_t2, 2) + "&co2p=" + String(co2_percent, 3) +
        "&rq=" + String(RQ, 2) + "&mist=" + String(mistState ? 1 : 0) +
        "&status=" + statusStr + "&alert=" + String(alertStatus > 0 ? 1 : 0);

  url.replace(" ", "%20");

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(15000);

  delay(1000);

  HTTPClient http;
  http.begin(client, url);
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  int httpCode = 0;
  int retry_count = 0;

  while (retry_count < 3) {
    if (retry_count > 0) {
      delay(2000);
    }

    httpCode = http.GET();

    if (httpCode > 0) {
      String payload = http.getString();
      Serial.println("Spreadsheet OK");
      break; 
    } else {
      Serial.print("Spreadsheet Gagal, Error: ");
      Serial.println(http.errorToString(httpCode).c_str());
      retry_count++;
    }
  }
  http.end();
}

// Sorting array float
void sortFloatArray(float *arr, int n) {
  for (int i = 0; i < n - 1; i++) {
    for (int j = 0; j < n - i - 1; j++) {
      if (arr[j] > arr[j + 1]) {
        float temp = arr[j];
        arr[j] = arr[j + 1];
        arr[j + 1] = temp;
      }
    }
  }
}

// Mengambil rata-rata O2 stabil
float getStableOOM202_mV(int numSamples, int delayMs) {
  if (numSamples <= 0)
    return 0;

  float *samples = new float[numSamples];
  ads.setGain(GAIN_SIXTEEN);

  for (int i = 0; i < numSamples; i++) {
    int16_t reading = ads.readADC_Differential_0_3();
    samples[i] = ads.computeVolts(reading) * 1000.0;
    delay(delayMs);
  }

  sortFloatArray(samples, numSamples);

  // Trim noise 20%
  int trim = numSamples * 0.2;
  int count = 0;
  float sum = 0;

  for (int i = trim; i < numSamples - trim; i++) {
    sum += samples[i];
    count++;
  }

  delete[] samples;

  return (count > 0) ? (sum / count) : 0;
}

// Kalibrasi Sensor O2
void calibrate_OOM202() {
  Serial.println("Memulai kalibrasi O2...");
  Serial.println("Pastikan mist OFF");

  // Ambil 200 sampel
  float avg_mV = getStableOOM202_mV(200, 25);

  o2_baseline_mV = avg_mV;

  Serial.print("Kalibrasi Selesai! Baseline: ");
  Serial.print(o2_baseline_mV, 3);
  Serial.println(" mV");
}