// Global MJPEG2SD declarations
//
// s60sc 2021, 2022, 2024, 2026

/** Do not change anything here unless you know what you are doing **/

#pragma once
#ifndef APPGLOBALS_H
#define APPGLOBALS_H

#include "globals.h"
#include "ESP32-CAM_MJPEG2SD.h"

// User's ESP32C3 board (auxiliary only)
#if defined(CONFIG_IDF_TARGET_ESP32C3)
#define AUXILIARY
#endif

#if !defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(CONFIG_IDF_TARGET_ESP32) && !defined(AUXILIARY)
#error "Must select ESP32 or ESP32S3 board for camera"
#endif

#ifndef AUXILIARY
#include "esp_camera.h"
#endif
#include "camera_pins.h"

#define APP_VER "10.10.4"
#define CFG_VER 43 // to determine if newer data files need to be loaded

#if INCLUDE_DRONE // camDrone.cpp, opticalFlow.cpp, usbDS4.cpp
//// #define ESPNOW_RECEIVER  // comment out to use USB DS4 on MJPEG2SD device for testing rather than via ESP-NOW
 #define INCLUDE_DS4 true
 #ifdef ESPNOW_RECEIVER
  #define INCLUDE_USBHOST false
 #else
  #ifndef AUXILIARY
   #define INCLUDE_USBHOST true
  #endif
 #endif // ESPNOW_RECEIVER
#endif // INCLUDE_DRONE

#if INCLUDE_DRONE
 // drone specific peripherals
 #define INCLUDE_UART true
 #define INCLUDE_I2C true
 #define USE_VL53L1X false
 #ifdef AUXILIARY
  #define GY91_BACKWARD  // comment out if GY-91 mounted with X axis forward
  #define USE_MPU true 
  #define USE_BMx280 true
  #define INCLUDE_PERIPH true
  #ifdef ARDUINO_USB_CDC_ON_BOOT
   #define INCLUDE_GNSS false // as UART0 being using as USB port
  #else
   #define INCLUDE_GNSS true 
  #endif
 #else
  // cam 
  #define INCLUDE_RTSP true 
 #endif // AUXILIARY
#endif // INCLUDE_DRONE

#define DEBUG_MEM false // leave as false
#define FLUSH_DELAY 0 // for debugging crashes
#define DBG_ON false // esp debug output
#define DBG_LVL ESP_LOG_ERROR // level to use if DBG_ON true: ESP_LOG_ERROR, ESP_LOG_WARN, ESP_LOG_INFO, ESP_LOG_DEBUG, ESP_LOG_VERBOSE
#define DOT_MAX 50
#define HOSTNAME_GRP 99

#if defined(AUXILIARY)
#define APP_NAME "ESP-CAM_AUX" // max 15 chars
#define INDEX_PAGE_PATH DATA_DIR "/Auxil" HTML_EXT
#elif defined(SIDE_ALARM)
#define APP_NAME "ESP-CAM_SIDE" // max 15 chars
#define INDEX_PAGE_PATH DATA_DIR "/SideAl" HTML_EXT
#define NO_SD
#else
#define APP_NAME "ESP-CAM_MJPEG" // max 15 chars
#define INDEX_PAGE_PATH DATA_DIR "/MJPEG2SD" HTML_EXT
#define NEED_PSRAM true
#define MIN_PSRAM 2
#endif

#define HTTP_CLIENTS 3 // http(s), ws(s), sse
#define MAX_STREAMS 4 // (web stream, playback, download), NVR, audio, subtitle
#define CAMERA_FB_COUNT 4 // keep enough camera buffers for capture plus active stream consumers
#define FILE_NAME_LEN 64
#define IN_FILE_NAME_LEN (FILE_NAME_LEN * 2)
#ifdef AUXILIARY
#define JSON_BUFF_LEN (8 * 1024)
#else
#define JSON_BUFF_LEN (32 * 1024) // set big enough to hold all file names in a folder
#endif
#define MAX_CONFIGS 230 // must be > number of entries in configs.txt
#define MIN_RAM 8 // min object size stored in ram instead of PSRAM default is 4096
#define MAX_RAM 4096 // max object size stored in ram instead of PSRAM default is 4096
#define TLS_HEAP (64 * 1024) // min free heap for TLS session
#define WARN_HEAP (32 * 1024) // low free heap warning
#define WARN_ALLOC (16 * 1024) // low free max allocatable free heap block
#define MAX_FRAME_WAIT 1200
#define RGB888_BYTES 3 // number of bytes per pixel
#define GRAYSCALE_BYTES 1 // number of bytes per pixel 
#define EXTHB_LEN 64

#ifdef NO_SD
#define STORAGE LittleFS
#else
#define STORAGE SD_MMC
#endif
#define GITHUB_PATH "/s60sc/ESP32-CAM_MJPEG2SD/master"
#define RAMSIZE (1024 * 8) // set this to multiple of SD card sector size (512 or 1024 bytes)
#define CHUNKSIZE (1024 * 4)
#define ISCAM // cam specific code in generic cpp files

#define AVI_EXT "avi"
#define CSV_EXT "csv"
#define SRT_EXT "srt"
#define AVI_HEADER_LEN 310 // AVI header length
#define CHUNK_HDR 8 // bytes per jpeg hdr in AVI 
#define WAVTEMP "/current.wav"
#define AVITEMP "/current.avi"
#define TLTEMP "/current.tl"
#define TELETEMP "/current.csv"
#define SRTTEMP "/current.srt"

#define DMA_BUFF_LEN 512 // used for I2S buffer size
#define DMA_BUFF_CNT 4
#define MIC_GAIN_CENTER 3 // mid point

#ifdef CONFIG_IDF_TARGET_ESP32S3 
#define SERVER_STACK_SIZE (1024 * 7)
#define DS18B20_STACK_SIZE (1024 * 2)
#else
#define SERVER_STACK_SIZE (1024 * 4)
#define DS18B20_STACK_SIZE (1024)
#endif
#define STICK_STACK_SIZE (1024 * 4)
#define BATT_STACK_SIZE (1024 * 2)
#define CAPTURE_STACK_SIZE (1024 * 4)
#define EMAIL_STACK_SIZE (1024 * 5)
#define FS_STACK_SIZE (1024 * 4)
#define LOG_STACK_SIZE (1024 * 3)
#define AUDIO_STACK_SIZE (1024 * 4)
#define MICREM_STACK_SIZE (1024 * 2)
#define MQTT_STACK_SIZE (1024 * 4)
#define PING_STACK_SIZE (1024 * 3)
#define PLAYBACK_STACK_SIZE (1024 * 2)
#define SERVO_STACK_SIZE (1024 * 1)
#define SUSTAIN0_STACK_SIZE (1024 * 5)
#define SUSTAINn_STACK_SIZE (1024 * 3)
#define TGRAM_STACK_SIZE (1024 * 5)
#define TELEM_STACK_SIZE (1024 * 4)
#define HB_STACK_SIZE (1024 * 2)
#define UART_STACK_SIZE (1024 * 2)
#define INTERCOM_STACK_SIZE (1024 * 2)
#define SENSOR_STACK_SIZE (1024 * 2)
#define GNSS_STACK_SIZE (1024 * 3)
#define STATUS_STACK_SIZE (1024 * 4)
#define CHECK_STACK_SIZE (1024 * 5)
#define DRONE_STACK_SIZE (1024 * 4)
#define LED_STACK_SIZE (1024 * 2)
#define ESPNOW_STACK_SIZE (1024 * 3)

// task priorities
#define CAPTURE_PRI 6
#define SUSTAIN_PRI 5
#define HTTP_PRI 5
#define STICK_PRI 5
#define AUDIO_PRI 5
#define INTERCOM_PRI 5
#define LOG_PRI 5
#define PLAY_PRI 4
#define TELEM_PRI 3
#define GNSS_PRI 3
#define TGRAM_PRI 1
#define EMAIL_PRI 1
#define FTP_PRI 1
#define MQTT_PRI 1
#define LED_PRI 1
#define SERVO_PRI 1
#define HB_PRI 1
#define UART_PRI 1
#define DS18B20_PRI 1
#define BATT_PRI 1
#define SENSOR_PRI 1
#define STATUS_PRI 1
#define CHECK_PRI 1
#define DRONE_PRI 7
#define ESPNOW_PRI 4

enum class DevStatus : uint8_t { READY, STARTING, FAILURE, Count };  // device status shown by LED
enum audioAction {NO_ACTION, UPDATE_CONFIG, RECORD_ACTION, PLAY_ACTION, PASS_ACTION, WAV_ACTION, STOP_ACTION};
enum stepperModel {BYJ_48, BIPOLAR_8mm};

/******************** Function declarations *******************/

struct mjpegStruct {
  size_t buffLen;
  size_t buffOffset;
  size_t jpegSize;
};

struct fnameStruct {
  uint8_t recFPS;
  uint32_t recDuration;
  uint16_t frameCnt;
};

// global app specific functions

void applyFilters();
void applyVolume();
void appShutdown();
void browserMicInput(uint8_t* wsMsg, size_t wsMsgLen);
void buildAviHdr(uint8_t FPS, uint8_t frameType, uint16_t frameCnt, bool isTL = false);
void buildAviIdx(size_t dataSize, bool isVid = true, bool isTL = false);
size_t buildSubtitle(int srtSeqNo, uint32_t sampleInterval);
void buzzerAlert(bool buzzerOn);
bool checkAccelMove();
bool checkGeofence(bool isArmed);
int8_t checkPotVol(int8_t adjVol);
bool checkSDFiles();
void currentStackUsage();
void displayAudioLed(int16_t audioSample);
void finalizeAviIndex(uint16_t frameCnt, bool isTL = false);
void finishAudioRecord(bool isValid);
float* getBMx280();
float* getGNSSdata();
float* getMPUdata();
void getNocturnal();
uint16_t getTofData(uint8_t whichI2C = 0);
mjpegStruct getNextFrame(bool firstCall = false);
bool getPIRval();
bool haveWavFile(bool isTL = false);
bool identifyBMx();
bool identifyMPU(char* _mpuModel);
bool initCam();
void intercom();
bool isNight(uint8_t nightSwitch);
void laserLevel() ;
void micTaskStatus();
void motorSpeed(int speedVal, bool leftMotor = true);
void openSDfile(const char* streamFile);
void prepAudio();
void prepAviIndex(bool isTL = false);
bool prepCam();
bool prepRecording();
void prepTelemetry();
void prepMic();
void prepMotors();
void prepRTSP();
void prepUart();
void setCamPan(int panVal);
void setCamTilt(int tiltVal);
uint8_t setFPS(uint8_t val);
uint8_t setFPSlookup(uint8_t val);
void setLamp(DevStatus s, uint8_t lampLevel);
void setLamp(DevStatus s, Brightness b);
void setLightsRC(bool lightsOn);
void setSteering(int steerVal);
void setStepperPin(uint8_t pinNum, uint8_t pinPos);
void setStickTimer(bool restartTimer, uint32_t interval = 0);
bool shareI2C(int sdaShare, int sclShare);
void startAudioRecord();
void startHeartbeat();
void startSustainTasks();
bool startTelemetry();
void stepperDone();
void stepperRun(float RPM, float revFraction, bool _clockwise, stepperModel thisStepper);
void stopPlaying(const char* reason);
void stopSustainTask(int taskId);
void stopTelemetry(const char* fileName);
void storeSensorData(bool fromStream);
void takePhotos(bool startPhotos);
void trackSteeering(int controlVal, bool steering);
float* updateBMx280();
float* updateMPU9250data();
size_t updateWavHeader();
bool waitForFrame();
size_t writeAviIndex(byte* clientBuf, size_t buffSize, bool isTL = false);
size_t writeWavFile(byte* clientBuf, size_t buffSize);

#ifndef AUXILIARY
bool checkMotion(camera_fb_t* fb, bool motionStatus, bool lightLevelOnly = false);
void keepFrame(camera_fb_t* fb);
#endif

#if INCLUDE_DRONE

enum FlightMode { MODE_HEIGHT_HOLD, MODE_POSITION_HOLD, MODE_HOVER, MODE_STATIONARY };

// DS4 controller data used for UART and ESP_NOW
struct AppControllerPacket {
  uint8_t command;   // 'F' indicates command for drone
  uint8_t button;    // button pressed identifier
  uint8_t state;     // 1 = pressed / active, 0 = released / inactive
  uint8_t trigger;   // trigger 0..255
  int8_t stickX;     // stick X, -128..0..127
  int8_t stickY;     // stick Y -128..0..127
};
using AppDataPacket = AppControllerPacket;

void appControllerCommand(const AppControllerPacket &p);
bool espNowConnect();
void espNowLinkLost();
void espNowLinkRestored();
bool espNowPrep();
void espNowCommand(const AppDataPacket &p);
void opticalFlow(const uint8_t* currBuff, size_t inWidth, size_t inHeight);
bool prepDrone();
bool prepUSB();
void processControllerCommand(const AppControllerPacket &p);
void releaseDS4inputs();
void setDronePinout();
void setGY91orientation();
void showControllerCommand(const AppControllerPacket &p);
#endif

/******************** Global app declarations *******************/

// motion detection parameters
extern int moveStartChecks; // checks per second for start motion
extern int moveStopSecs; // secs between each check for stop, also determines post motion time

// motion recording parameters
extern int detectMotionFrames; // min sequence of changed frames to confirm motion 
extern int detectNightFrames; // frames of sequential darkness to avoid spurious day / night switching
extern int detectNumBands;
extern int detectStartBand;
extern int detectEndBand; // inclusive
extern int detectChangeThreshold; // min difference in pixel comparison to indicate a change
extern bool mlUse; // whether to use ML for motion detection, requires INCLUDE_TINYML to be true
extern float mlProbability; // minimum probability (0.0 - 1.0) for positive classification

// record timelapse avi independently of motion capture, file name has same format as avi except ends with T
extern int tlSecsBetweenFrames; // too short interval will interfere with other activities
extern int tlDurationMins; // a new file starts when previous ends
extern int tlPlaybackFPS;  // rate to playback the timelapse, min 1 

// status & control fields 
extern const char* appConfig;
extern bool autoUpload;
extern bool dbgMotion;
extern bool doPlayback;
extern bool doRecording; // whether to capture to SD or not
extern bool forceRecord; // Recording enabled by rec button or dashcam slider
extern uint8_t FPS;
extern uint8_t fsizePtr; // index to frameData[] for record
extern std::atomic<bool> isCapturing;
extern uint8_t lightLevel;
extern uint8_t lampLevel;  
extern int micGain;
extern int8_t ampVol;
extern uint8_t minSeconds; // default min video length (includes moveStopSecs time)
extern float motionVal;  // motion sensitivity setting - min percentage of changed pixels that constitute a movement
extern uint8_t nightSwitch; // initial white level % for night/day switching
extern bool nightTime;
extern bool setGetNocturnal;
extern std::atomic<bool> stopPlayback;
extern bool useMotion; // whether to use camera for motion detection (with motionDetect.cpp)  
extern uint8_t colorDepth;
extern bool timeLapseOn; // enable time lapse recording
extern int dashCamOn; // enable continuous recording, with given interval
extern int maxFrames;
extern uint8_t xclkMhz;
extern char camModel[];
extern bool doKeepFrame;
extern int alertMax; // too many could cause account suspension (daily emails)
extern bool streamVid;
extern bool streamAud;
extern bool streamSrt;
extern uint8_t numStreams;
extern uint8_t vidStreams;

#ifndef AUXILIARY
extern framesize_t maxFS;
#endif

// buffers
extern uint8_t iSDbuffer[];
extern uint8_t aviHeader[];
extern const uint8_t dcBuf[]; // 00dc
extern const uint8_t wbBuf[]; // 01wb
#ifndef AUXILIARY
struct StreamFrame {
  camera_fb_t* owner;
  uint8_t* data;
  size_t size;
};
bool retainCapturedFrame(camera_fb_t* frame);
void publishStreamFrame(uint8_t taskNum, camera_fb_t* frame);
StreamFrame getStreamFrame(uint8_t taskNum);
void releaseStreamFrame(uint8_t taskNum, StreamFrame frame);
void setStreamFrameActive(uint8_t taskNum, bool active);
void releaseCapturedFrame(camera_fb_t* frame);
#endif
extern uint8_t* motionJpeg;
extern size_t motionJpegLen;
extern uint8_t* audioBuffer;
extern size_t audioBytes;
extern char srtBuffer[];
extern size_t srtBytes;
extern size_t maxFrameBuffSize;
extern char saveFailure[];

// Auxiliary use
extern bool useUart;
extern int uartTxdPin;
extern int uartRxdPin;

// peripherals used
extern bool pirUse; // true to use PIR or radar sensor (RCWL-0516) for motion detection
extern bool accelUse; // true to use MPU6050 or MPU9250 accelerometer for motion detection
extern int accelDeg; // minimum accelerometer movement for motion detection
extern bool lampAuto; // if true in conjunction with usePir, switch on lamp when PIR activated
extern bool lampNight;
extern int lampType;
extern int lampMode;
extern int lampActiveHi;
extern bool voltUse; // true to report on ADC pin eg for for battery
extern bool wakeUse;
extern bool buzzerUse; // true to use active buzzer
extern int buzzerPin; 
extern int buzzerDuration; 
extern int relayPin;
extern bool relayMode;

// sensors 
extern int pirPin; // if usePir is true
extern int lampPin; // if useLamp is true
extern int lightsPin;
extern bool teleUse;
extern int srtInterval;
extern bool pirVal;

// Pan / Tilt Servos 
extern int servoPanPin; 
extern int servoTiltPin;
// ambient / module temperature reading 
extern int ds18b20Pin; // if INCLUDE_DS18B20 true
// batt monitoring 
extern int voltPin; 

// audio
extern bool AudActive;
extern int micSckPin; // I2S SCK 
extern int micSWsPin;  // I2S WS / PDM CLK
extern int micSdPin;  // I2S SD / PDM DAT
extern bool micRem;
extern bool spkrRem; // true to use browser speaker
extern int mampBckIo; 
extern int mampSwsIo;
extern int mampSdIo;
extern std::atomic<bool> stopAudio;
extern std::atomic<audioAction> THIS_ACTION;
extern uint32_t SAMPLE_RATE; // audio sample rate
extern SemaphoreHandle_t audioReadySemaphore;

// configure for specific servo model, eg for SG90
extern int servoDelay;
extern int servoMinAngle; // degrees
extern int servoMaxAngle;
extern int servoMinPulseWidth; // usecs
extern int servoMaxPulseWidth;
extern int servoCenter;
extern bool SVactive;

// battery monitor
extern int voltDivider;
extern float voltLow;
extern int voltInterval;

// stepper motor
extern bool stepperUse;
extern uint8_t stepINpins[];

// Motors and RC
extern bool useBDC;
extern int motorRevPin;
extern int motorFwdPin;
extern int motorRevPinR;
extern int motorFwdPinR;
extern bool trackSteer;
extern int servoSteerPin;
extern int lightsRCpin;
extern char AuxIP[];
extern int pwmFreq;
extern int maxSteerAngle;
extern int maxTurnSpeed;
extern int maxDutyCycle;
extern int minDutyCycle;
extern bool allowReverse;
extern bool autoControl;
extern int waitTime;
extern int heartbeatRC;
extern bool stickUse;
extern int stickzPushPin;
extern int stickXpin;
extern int stickYpin;

// External Heartbeat
extern bool external_heartbeat_active;
extern char external_heartbeat_domain[]; //External Heartbeat domain/IP  
extern char external_heartbeat_uri[];    //External Heartbeat uri (i.e. /myesp32-cam-hub/index.php)
extern int external_heartbeat_port;      //External Heartbeat server port to connect.  
extern char external_heartbeat_token[];  //External Heartbeat server auth token.  

// photogrammetry
extern bool PGactive; 
extern bool clockWise;
extern uint8_t timeForFocus; // in secs
extern uint8_t timeForPhoto; // in secs
extern int pinShutter;
extern int pinFocus;
extern uint8_t photosDone;
extern float gearing;
extern uint8_t numberOfPhotos;
extern float tRPM;
extern bool extCam;

// RTSP 
extern int quality; // Variable to hold quality for RTSP frame
extern bool rtspVideo;
extern bool rtspAudio;
extern bool rtspSubtitles;
extern int rtspPort;
extern uint16_t rtpVideoPort;
extern uint16_t rtpAudioPort;
extern uint16_t rtpSubtitlesPort;
extern char RTP_ip[];
extern uint8_t rtspMaxClients;
extern uint8_t rtpTTL;
extern char RTSP_Name[];
extern char RTSP_Pass[];

// task handling
extern TaskHandle_t battHandle;
extern TaskHandle_t captureHandle;
extern TaskHandle_t DS18B20handle;
extern TaskHandle_t emailHandle;
extern TaskHandle_t fsHandle;
extern TaskHandle_t logHandle;
extern TaskHandle_t mqttTaskHandle;
extern TaskHandle_t playbackHandle;
extern esp_ping_handle_t pingHandle;
extern TaskHandle_t servoHandle;
extern TaskHandle_t stickHandle;
extern TaskHandle_t sustainHandle[];
extern TaskHandle_t telegramHandle;
extern TaskHandle_t telemetryHandle;
extern TaskHandle_t uartRxHandle;
extern TaskHandle_t audioHandle;
extern SemaphoreHandle_t frameSemaphore[];
extern SemaphoreHandle_t motionSemaphore;

// drone
extern int motorRL;
extern int motorFL;
extern int motorRR;
extern int motorFR;
extern int gnssTxdPin;
extern int gnssRxdPin;

/************************** structures ********************************/

struct frameStruct {
  const char* frameSizeStr;
  const uint16_t frameWidth;
  const uint16_t frameHeight;
  const uint16_t defaultFPS;
  const uint8_t scaleFactor; // (0..3) see esp_jpeg_image_scale_t
  const uint8_t sampleRate; // (1..N)
};

// indexed by frame size - needs to be consistent with sensor.h framesize_t enum
// and update corresponding frameSizeData[] entries in avi.cpp 
// https://github.com/espressif/esp32-camera/blob/master/driver/include/sensor.h
const frameStruct frameData[] = {
  {"96X96", 96, 96, 30, 0, 1},     // 2MP sensors // PY260
  {"QQVGA", 160, 120, 30, 0, 1},
  {"128X128", 128, 128, 30, 0, 1}, // PY260
  {"QCIF", 176, 144, 30, 1, 1}, 
  {"HQVGA", 240, 176, 30, 2, 1}, 
  {"240X240", 240, 240, 30, 2, 1}, 
  {"QVGA", 320, 240, 30, 2, 1},    // PY260
  {"320X320", 320, 320, 30, 2, 1}, // PY260 only
  {"CIF", 400, 296, 30, 2, 1},  
  {"HVGA", 480, 320, 30, 2, 1}, 
  {"VGA", 640, 480, 20, 3, 1},     // PY260
  {"SVGA", 800, 600, 20, 3, 1}, 
  {"XGA", 1024, 768, 5, 3, 1},   
  {"HD", 1280, 720, 5, 3, 1},      // PY260
  {"SXGA", 1280, 1024, 5, 3, 1}, 
  {"UXGA", 1600, 1200, 5, 4, 1},   // PY260
  {"FHD", 1920, 1080, 5, 3, 1},    // 3MP Sensors only // PY260
  {"P_HD", 720, 1280, 5, 3, 1},    //
  {"P_3MP", 864, 1536, 5, 3, 1},   //
  {"QXGA", 2048, 1536, 5, 4, 1},
  {"QHD", 2560, 1440, 5, 4, 1},    // 5MP Sensors only
  {"WQXGA", 2560, 1600, 5, 4, 1},  //
  {"P_FHD", 1080, 1920, 5, 4, 1},  //
  {"QSXGA", 2560, 1920, 4, 4, 1},  //
  {"5MP", 2592, 1944, 4, 4, 1}     // PY260 only
};

#endif // APPGLOBALS_H