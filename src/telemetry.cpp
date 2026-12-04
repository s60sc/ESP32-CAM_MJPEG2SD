//
// Telemetry data recorded to storage during camera recording
// Formatted as CSV file for presentation in spreadsheet
// and as a SRT file to provide video subtitles when used with a media player
// Sensor data obtained from user supplied libraries and code
// Need to check 'Use telemetry recording' under Peripherals button on Edit Config web page
// and have downloaded relevant device libraries.
// Best used on ESP32S3, not tested on ESP32

// s60sc 2023, 2024

#include "appGlobals.h"

#if INCLUDE_TELEM
#if !INCLUDE_I2C
#error "Need INCLUDE_I2C true"
#endif

// If separate I2C pins are not defined, then the telemetry I2C devices
// share the camera I2C pins: SIOD_GPIO_NUM and SIOC_GPIO_NUM in camera_pins.h are shared

#define NUM_BUFF 2 // CSV, SRT
#define MAX_LINE_LEN 128 // adjust to be max size of formatted telemetry row

TaskHandle_t telemetryHandle = NULL;
bool teleUse = false;
static int teleInterval = 1;
static char* teleBuf[NUM_BUFF]; // csv and srt telemetry data buffers
static size_t highPoint[NUM_BUFF]; // indexes to buffers
static std::atomic<bool> capturing = false;
static char teleFileName[FILE_NAME_LEN];
char srtBuffer[MAX_LINE_LEN]; // store each srt entry, for subtitle streaming
char csvHeader[MAX_LINE_LEN]; // column headers for CSV file
size_t srtBytes = 0;

/*************** USER TO MODIFY CODE BELOW for REQUIRED SENSORS ******************/

// example code for BMx280 and MPU9250 I2C sensors 
// if using GY-91 board (combination BMP280 + MPU9250), 
//  then in periphsI2C.cpp, set both USE_BMx280 and USE_MPU9250 to true
// GY-91 best powered via 5V to VIN (using internal LDO) than direct 3V3

// user defined CSV header row per device used, must start with a comma
#define BMP_CSV ",Temperature (C),Pressure (mb),Altitude (m)"
#define BME_CSV ",Humidity (%)"
#define MPU_CSV ",Pitch°,Roll°,Heading°"
// user defined SRT content line per device used, must start with 2 spaces
#define BMP_SRT "  %0.1fC  %0.1fmb  %0.1fm"
#define BME_SRT "  %0.1fRH "
#define MPU_SRT "  P:%0.1f° R:%0.1f° H:%0.1f°"


static bool isBME = false;
static bool haveBMX = false;
static bool haveMPU = false;

static bool setupSensors() {
  // setup required sensors
  bool res = false;
#if USE_BMx280  
  if (checkI2Cdevice("BMx280")) {
    isBME = identifyBMx();
    strncat(csvHeader, BMP_CSV, MAX_LINE_LEN - strlen(csvHeader) - 1);
    if (isBME) strncat(csvHeader, BME_CSV, MAX_LINE_LEN - strlen(csvHeader) - 1);
    haveBMX = res = true;
  }
#endif

#if USE_MPU
  if (checkI2Cdevice("MPUxxxx")) {
    strncat(csvHeader, MPU_CSV, MAX_LINE_LEN - strlen(csvHeader) - 1);
    haveMPU = res = true;
  }
#endif

  return res; 
}

static void getSensorData() {
  // get sensor data and format as csv row & srt entry in buffers
#if USE_BMx280
  if (haveBMX) {
    float* bmxData = getBMx280();
    highPoint[0] += snprintf(teleBuf[0] + highPoint[0], MAX_LINE_LEN, ",%0.1f,%0.1f,%0.1f", bmxData[0], bmxData[1], bmxData[2]);
    highPoint[1] += snprintf(teleBuf[1] + highPoint[1], MAX_LINE_LEN, BMP_SRT, bmxData[0], bmxData[1], bmxData[2]);
    if (isBME) {
      highPoint[0] += snprintf(teleBuf[0] + highPoint[0], MAX_LINE_LEN, ",%0.1f", bmxData[3]);
      highPoint[1] += snprintf(teleBuf[1] + highPoint[1], MAX_LINE_LEN, BME_SRT, bmxData[3]);
    } else {
    }
  #if INCLUDE_MQTT
    if (mqtt_active) {
      sprintf(jsonBuff, "{\"Temp\":\"%0.1f\", \"TIME\":\"%s\"}", bmxData[0], esp_log_system_timestamp());
      mqttPublish(jsonBuff);
    }
  #endif
  }
#endif

#if (USE_MPU)
  if (haveMPU) {
    float* mpuData = getMPUdata();
    highPoint[0] += snprintf(teleBuf[0] + highPoint[0], MAX_LINE_LEN, ",%0.1f,%0.1f,%0.1f", mpuData[0], mpuData[1], mpuData[2]); 
    highPoint[1] += snprintf(teleBuf[1] + highPoint[1], MAX_LINE_LEN, MPU_SRT, mpuData[0], mpuData[1], mpuData[2]);  
  }
#endif
}

/*************** LEAVE CODE BELOW AS IS UNLESS YOU KNOW WHAT YOURE DOING ******************/

void storeSensorData(bool fromStream) {
  // can be called from telemetry task or streaming task
  if (fromStream) {
    // called from streaming task
    if (capturing.load(std::memory_order_relaxed)) return; // as being stored by telemetry task
    else highPoint[0] = highPoint[1] = 0;
  }
  size_t startData = highPoint[1];
  getSensorData();
  if (!srtBytes) { 
    srtBytes = min(highPoint[1] - startData, (size_t)(MAX_LINE_LEN - 1));
    memcpy(srtBuffer, teleBuf[1] + startData, srtBytes);
    srtBuffer[srtBytes] = 0;
  }
}

static void telemetryTask(void* pvParameters) {
  uint32_t sampleInterval = 1000 * (teleInterval < 1 ? 1 : teleInterval);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    capturing.store(true, std::memory_order_relaxed);
    int srtSeqNo = 1;
    uint32_t srtTime = 0;
    char timeStr[10];
    // open storage files
    if (STORAGE.exists(TELETEMP)) STORAGE.remove(TELETEMP);
    if (STORAGE.exists(SRTTEMP)) STORAGE.remove(SRTTEMP);
    File teleFile = STORAGE.open(TELETEMP, FILE_WRITE);
    File srtFile = STORAGE.open(SRTTEMP, FILE_WRITE);
    // write CSV header row to buffer
    highPoint[0] = sprintf(teleBuf[0], "Time%s\n", csvHeader); 
    highPoint[1] = 0;
    
    // loop while camera recording
    while (capturing.load(std::memory_order_relaxed)) {
      uint32_t startTime = millis();
      // write header for this subtitle
      formatElapsedTime(timeStr, srtTime, true);
      highPoint[1] += snprintf(teleBuf[1] + highPoint[1], MAX_LINE_LEN, "%d\n%s,000 --> ", srtSeqNo++, timeStr);
      srtTime += sampleInterval;
      formatElapsedTime(timeStr, srtTime, true);
      highPoint[1] += snprintf(teleBuf[1] + highPoint[1], MAX_LINE_LEN,"%s,000\n", timeStr);
      // write current time for csv row and srt entry
      time_t currEpoch = getEpoch();
      for (int i = 0; i < NUM_BUFF; i++) highPoint[i] += strftime(teleBuf[i] + highPoint[i], 10, "%H:%M:%S", localtime(&currEpoch));
      // get and store data from sensors 
      storeSensorData(false);
      // add newline to finish row
      highPoint[0] += sprintf(teleBuf[0] + highPoint[0], "\n"); 
      highPoint[1] += sprintf(teleBuf[1] + highPoint[1], "\n\n");
      
      // if marker overflows buffer, write to storage
      for (int i = 0; i < NUM_BUFF; i++) {
        if (highPoint[i] >= RAMSIZE) {
          highPoint[i] -= RAMSIZE;
          if (i) srtFile.write((uint8_t*)teleBuf[i], RAMSIZE);
          else teleFile.write((uint8_t*)teleBuf[i], RAMSIZE);
          // push overflow to buffer start
          memcpy(teleBuf[i], teleBuf[i]+RAMSIZE, highPoint[i]);
        }
      }
      // wait for next collection interval
     uint32_t elapsedTime = millis() - startTime;
     if (elapsedTime < sampleInterval) vTaskDelay(pdMS_TO_TICKS(sampleInterval - elapsedTime));
    }
    
    // capture finished, write remaining buff to storage 
    if (highPoint[0]) teleFile.write((uint8_t*)teleBuf[0], highPoint[0]);
    if (highPoint[1]) srtFile.write((uint8_t*)teleBuf[1], highPoint[1]);
    teleFile.close();
    srtFile.close();
    // rename temp files to specific file names using avi file name with relevant extension
    changeExtension(teleFileName, CSV_EXT);
    STORAGE.rename(TELETEMP, teleFileName);
    changeExtension(teleFileName, SRT_EXT);
    STORAGE.rename(SRTTEMP, teleFileName);
    LOG_INF("Saved %d entries in telemetry files", srtSeqNo);
  }
}

void prepTelemetry() {
  // called by app initialisation
  if (teleUse) {
    teleInterval = srtInterval;
    for (int i=0; i < NUM_BUFF; i++) teleBuf[i] = psramFound() ? (char*)ps_malloc(RAMSIZE + MAX_LINE_LEN) : (char*)malloc(RAMSIZE + MAX_LINE_LEN);
    if (setupSensors()) xTaskCreateWithCaps(&telemetryTask, "telemetryTask", TELEM_STACK_SIZE, NULL, TELEM_PRI, &telemetryHandle, STACK_MEM);
    else teleUse = false;
    LOG_INF("Telemetry recording %s available", teleUse ? "is" : "NOT");
    debugMemory("prepTelemetry");
  }
}

bool startTelemetry() {
  // called when camera recording started
  bool res = true;
  if (teleUse && telemetryHandle != NULL) xTaskNotifyGive(telemetryHandle); // wake up task
  else res = false;
  return res;
}

void stopTelemetry(const char* fileName) {
  // called when camera recording stopped
  if (teleUse) strcpy(teleFileName, fileName); 
  capturing.store(false, std::memory_order_relaxed); // stop task
}

#endif
