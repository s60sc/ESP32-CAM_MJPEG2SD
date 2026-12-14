/*
  Capture ESP32 Cam JPEG images into a AVI file and store on SD
  matches file writes to the SD card sector size.
  AVI files stored on the SD card can also be selected and streamed to a browser.

  s60sc 2020 - 2026
*/

#include "appGlobals.h"

#ifndef AUXILIARY

#include <charconv> // Required for std::from_chars (better atoi)
#if INCLUDE_AF
#if __has_include("../libraries/OV5640_Auto_Focus_for_ESP32_Camera/src/ESP32_OV5640_AF.h")
#include <ESP32_OV5640_AF.h>
OV5640 ov5640AF = OV5640();
#else
#error "Need to install OV5640_Auto_Focus_for_ESP32_Camera library"
#endif
#endif // INCLUDE_AF

// user parameters set from web
bool useMotion = true; // whether to use camera for motion detection (with motionDetect.cpp)
bool forceRecord = false; // Recording enabled by rec button or dashcam

// motion detection parameters
int moveStartChecks = 5; // checks per second for start motion
int moveStopSecs = 2; // secs between each check for stop, also determines post motion time
int maxFrames = 20000; // maximum number of frames in video before auto close

// record timelapse avi independently of motion capture, file name has same format as avi except ends with T
int tlSecsBetweenFrames; // too short interval will interfere with other activities
int tlDurationMins; // a new file starts when previous ends
int tlPlaybackFPS;  // rate to playback the timelapse, min 1

// status & control fields
uint8_t FPS = 0;
static uint16_t FPSinterval; // cycle time per frame
bool nightTime = false;
uint8_t fsizePtr; // index to frameData[]
uint8_t minSeconds = 5; // default min video length (includes POST_MOTION_TIME)
bool doRecording = true; // whether to capture to SD or not
uint8_t xclkMhz = 20; // camera clock rate MHz
bool doKeepFrame = false;
static bool haveSrt = false;
char camModel[11];
static int siodGpio = SIOD_GPIO_NUM;
static int siocGpio = SIOC_GPIO_NUM;
size_t maxFrameBuffSize;
static int frameLimit;
char saveFailure[SF_LEN] = {0};

// SD card storage buffer (kept global to avoid struct bloat)
uint8_t iSDbuffer[(RAMSIZE + CHUNK_HDR) * 2];
static File aviFile;
static char aviFileName[FILE_NAME_LEN];

// SD playback objects (kept global to avoid struct bloat)
static File playbackFile;
static char partName[FILE_NAME_LEN];
bool doPlayback = false; // controls playback

// State structure for processFrame to reduce active registers and optimize cache.
// Fields are grouped by size and ordered by first access to optimize hardware prefetcher.
struct MotionCheckState {
  // 4-byte fields (ordered by first access)
  uint32_t lastRecoveryTime;    // First access: recovery check
  uint32_t recoveryAttempts;    // Second access: recovery check
  uint32_t lastFrameRefWarning; // Third access: frame retention check
  uint32_t lastStallLogTime;    // Fourth access: stream stall check
  int32_t  lastStalledStream;   // Fifth access: stream stall check
  
  // 1-byte fields (ordered by first access)
  bool     haveMotion;          // Sixth access: motion state
}; // Total size: 21 bytes + 3 bytes padding = 24 bytes (fits in one cache line)

static MotionCheckState motionState = {0, 0, 0, 0, -1, false};

// State structure for AVI recording to reduce active registers and optimize cache.
// Fields are grouped by size and ordered by first access to optimize hardware prefetcher.
struct AviRecordState {
  // 4-byte fields (ordered by first access in openAvi/saveFrame/closeAvi)
  uint32_t oTime;         // Time required to open the AVI file.
  uint32_t startTime;     // Timestamp when the recording started.
  uint32_t dTimeTot;      // Total time spent monitoring or decoding frames.
  uint32_t fTimeTot;      // Total time spent buffering frame data.
  uint32_t wTimeTot;      // Total time spent writing data to the SD card.
  uint32_t vidSize;       // Total accumulated size of the recorded video.
  size_t highPoint;       // Current write position in the SD buffer.
  uint32_t cTime;         // Time required to close and finalize the AVI file.
  
  // 2-byte fields
  uint16_t frameCnt;      // Total number of frames recorded.
}; // Total size: 34 bytes + 2 bytes padding = 36 bytes

static AviRecordState recordState = {0};

// State structure for AVI playback to reduce active registers and optimize cache.
// Fields are grouped by size and ordered by first access to optimize hardware prefetcher.
struct AviPlaybackState {
  // 4-byte fields (ordered by first access in openSDfile/getNextFrame/readSD)
  uint32_t recDuration;   // Original recording duration in seconds.
  uint32_t sTime;         // Timestamp when the streaming playback started.
  uint32_t hTime;         // Timestamp of the last HTTP send operation.
  uint32_t hTimeTot;      // Total time spent on HTTP send operations.
  uint32_t tTimeTot;      // Total time spent waiting for frame rate intervals.
  size_t remainingFrame;  // Number of bytes remaining in the current JPEG frame.
  size_t buffLen;         // Length of the current data block read from the SD card.
  size_t buffOffset;      // Current read offset within the playback buffer.
  size_t readLen;         // Number of bytes read in the latest SD card operation.
  TickType_t lastWake;    // Tick count of the last frame rate delay.
  TickType_t period;      // Tick duration for the target playback frame rate.
  uint32_t vidSize;       // Total accumulated size of the streamed video data.
  uint32_t fTimeTot;      // Total time spent processing playback buffers.
  uint32_t wTimeTot;      // Total time spent reading from the SD card.
  
  // 2-byte fields
  uint16_t recFPSinterval;// Milliseconds between frames for the recorded FPS.
  uint16_t frameCnt;      // Total number of frames streamed during playback.
  
  // 1-byte fields
  uint8_t recFPS;         // Original recorded frames per second.
  bool remainingBuff;     // Flag indicating if the current buffer still contains data.
  bool completedPlayback; // Flag indicating if playback finished normally.
}; // Total size: 63 bytes + 1 byte padding = 64 bytes (fits exactly in one cache line)

static AviPlaybackState playbackState = {0};

// task control
TaskHandle_t captureHandle = NULL;
TaskHandle_t playbackHandle = NULL;
static SemaphoreHandle_t readSemaphore;
SemaphoreHandle_t frameSemaphore[MAX_STREAMS] = {NULL};
SemaphoreHandle_t motionSemaphore = NULL;
SemaphoreHandle_t aviMutex = NULL;
static SemaphoreHandle_t frameReadySemaphore = NULL; // Event-driven wait for kept frame
static std::atomic<bool> isPlaying = false; // controls playback on app
std::atomic<bool> isCapturing = false;
std::atomic<bool> stopPlayback = false; // controls if playback allowed
bool timeLapseOn = false;
int dashCamOn = 0; // whether to use / duration of dashcam style continuous recording

framesize_t maxFS = FRAMESIZE_SVGA; // default

struct CapturedFrameRef {
  camera_fb_t* frame = nullptr;
  uint8_t references = 0;
};

DRAM_ATTR static StreamFrame streamFrame[MAX_STREAMS] = {};
DRAM_ATTR static CapturedFrameRef capturedFrameRefs[CAMERA_FB_COUNT];
DRAM_ATTR static bool streamFrameActive[MAX_STREAMS] = {};
DRAM_ATTR static portMUX_TYPE capturedFrameMux = portMUX_INITIALIZER_UNLOCKED;

static CapturedFrameRef* findCapturedFrameRef(camera_fb_t* frame) {
  for (auto& frameRef : capturedFrameRefs) {
    if (frameRef.frame == frame) return &frameRef;
  }
  return nullptr;
}

static camera_fb_t* releaseCapturedFrameRefLocked(camera_fb_t* frame) {
  CapturedFrameRef* frameRef = findCapturedFrameRef(frame);
  if (frameRef == nullptr || frameRef->references == 0) return nullptr;
  if (--frameRef->references == 0) {
    frameRef->frame = nullptr;
    return frame;
  }
  return nullptr;
}

bool retainCapturedFrame(camera_fb_t* frame) {
  if (frame == nullptr) return false;

  bool retained = false;
  portENTER_CRITICAL(&capturedFrameMux);
  for (auto& frameRef : capturedFrameRefs) {
    if (frameRef.frame == nullptr) {
      frameRef.frame = frame;
      frameRef.references = 1;
      retained = true;
      break;
    }
  }
  portEXIT_CRITICAL(&capturedFrameMux);
  return retained;
}

void publishStreamFrame(uint8_t taskNum, camera_fb_t* frame) {
  if (taskNum >= vidStreams || taskNum >= MAX_STREAMS || frameSemaphore[taskNum] == nullptr) return;

  bool published = false;
  portENTER_CRITICAL(&capturedFrameMux);
  if (streamFrameActive[taskNum] && streamFrame[taskNum].owner == nullptr) {
    CapturedFrameRef* frameRef = findCapturedFrameRef(frame);
    if (frameRef != nullptr && frameRef->references > 0) {
      ++frameRef->references;
      streamFrame[taskNum] = {frame, frame->buf, frame->len};
      published = true;
    }
  }
  portEXIT_CRITICAL(&capturedFrameMux);

  if (published) xSemaphoreGive(frameSemaphore[taskNum]);
}

StreamFrame getStreamFrame(uint8_t taskNum) {
  if (taskNum >= MAX_STREAMS) return {};

  StreamFrame frame = {};
  // Keep the slot occupied until release so a slow consumer cannot queue more frames.
  portENTER_CRITICAL(&capturedFrameMux);
  frame = streamFrame[taskNum];
  portEXIT_CRITICAL(&capturedFrameMux);
  return frame;
}

void releaseStreamFrame(uint8_t taskNum, StreamFrame frame) {
  if (taskNum >= MAX_STREAMS || frame.owner == nullptr) return;

  camera_fb_t* frameToReturn = nullptr;
  portENTER_CRITICAL(&capturedFrameMux);
  if (streamFrame[taskNum].owner == frame.owner) {
    streamFrame[taskNum] = {};
    frameToReturn = releaseCapturedFrameRefLocked(frame.owner);
  }
  portEXIT_CRITICAL(&capturedFrameMux);

  if (frameToReturn != nullptr) esp_camera_fb_return(frameToReturn);
}

void setStreamFrameActive(uint8_t taskNum, bool active) {
  if (taskNum >= MAX_STREAMS) return;

  camera_fb_t* frameToReturn = nullptr;
  portENTER_CRITICAL(&capturedFrameMux);
  streamFrameActive[taskNum] = active;
  if (streamFrame[taskNum].owner != nullptr) {
    camera_fb_t* frame = streamFrame[taskNum].owner;
    streamFrame[taskNum] = {};
    frameToReturn = releaseCapturedFrameRefLocked(frame);
  }
  portEXIT_CRITICAL(&capturedFrameMux);

  if (frameToReturn != nullptr) esp_camera_fb_return(frameToReturn);
}

void releaseCapturedFrame(camera_fb_t* frame) {
  if (frame == nullptr) return;

  camera_fb_t* frameToReturn = nullptr;
  portENTER_CRITICAL(&capturedFrameMux);
  frameToReturn = releaseCapturedFrameRefLocked(frame);
  portEXIT_CRITICAL(&capturedFrameMux);

  if (frameToReturn != nullptr) esp_camera_fb_return(frameToReturn);
}

/**************** capture AVI  ************************/

// Consolidated AVI chunk header creation logic to reduce code size and improve maintainability.
static inline size_t buildAviChunkHeader(uint8_t* buffer, size_t jpegLen) {
  uint16_t filler = (4 - (jpegLen & 0x00000003)) & 0x00000003;
  size_t jpegSize = jpegLen + filler;
  memcpy(buffer, dcBuf, 4);
  memcpy(buffer + 4, &jpegSize, 4);
  return jpegSize;
}

static void openAvi() {
  // derive filename from date & time, store in date folder
  // time to open a new file on SD increases with the number of files already present
  recordState.oTime = millis();
  LOG_CMD("#SR"); // notify browser of recording start
  dateFormat(partName, sizeof(partName), true);
  STORAGE.mkdir(partName); // make date folder if not present
  dateFormat(partName, sizeof(partName), false);
  // open avi file with temporary name
  aviFile = STORAGE.open(AVITEMP, FILE_WRITE);
  recordState.oTime = millis() - recordState.oTime;
  LOG_VRB("File opening time: %lums", recordState.oTime);
#if INCLUDE_AUDIO
  startAudioRecord();
#endif
#if INCLUDE_TELEM
  haveSrt = startTelemetry();
#endif
  // initialisation of counters
  recordState.startTime = millis();
  recordState.frameCnt = 0;
  recordState.fTimeTot = 0;
  recordState.wTimeTot = 0;
  recordState.dTimeTot = 0;
  recordState.vidSize = 0;
  recordState.highPoint = AVI_HEADER_LEN; // allot space for AVI header
  prepAviIndex();
}

static inline bool doMonitor(bool capturing) {
  // monitor incoming frames for motion
  static uint16_t motionCnt = 0;
  // ratio for monitoring stop during capture / movement prior to capture
  uint16_t checkRate = (capturing) ? FPS * moveStopSecs : FPS / (moveStartChecks > 0 ? moveStartChecks : 1);
  if (!checkRate) checkRate = 1;
  if (++motionCnt / checkRate) motionCnt = 0; // time to check for motion
  return !(bool)motionCnt;
}

static void timeLapse(camera_fb_t* fb, bool tlStop = false) {
  // record a time lapse avi
  // Note that if FPS changed during time lapse recording, the time lapse counters wont be modified
  static int frameCntTL, requiredFrames, intervalCnt = 0;
  static int intervalMark = tlSecsBetweenFrames * FPS;
  static File tlFile;
  static char TLname[FILE_NAME_LEN];
  if (tlStop) {
    // force save of file on controlled shutdown
    intervalCnt = 0;
    requiredFrames = frameCntTL - 1;
  }
  if (timeLapseOn) {
    if (timeSynchronized) {
      if (!frameCntTL) {
        // initialise time lapse avi
        int safeTlSecs = (tlSecsBetweenFrames > 0) ? tlSecsBetweenFrames : 1; // Guard against division by zero.
        requiredFrames = tlDurationMins * 60 / safeTlSecs;
        if (requiredFrames > maxFrames) {
          LOG_WRN("Frames required for timelapse %u reduced to max frame limit %u", requiredFrames, maxFrames);
          requiredFrames = maxFrames;
        }
        dateFormat(partName, sizeof(partName), true);
        STORAGE.mkdir(partName); // make date folder if not present
        dateFormat(partName, sizeof(partName), false);
        int tlen = snprintf(TLname, FILE_NAME_LEN - 1, "%s_%s_%u_%u_T.%s",
                            partName, frameData[fsizePtr].frameSizeStr, tlPlaybackFPS, tlDurationMins, AVI_EXT);
        if (tlen > FILE_NAME_LEN - 1) LOG_WRN("file name truncated");
        if (STORAGE.exists(TLTEMP)) STORAGE.remove(TLTEMP);
        tlFile = STORAGE.open(TLTEMP, FILE_WRITE);
        tlFile.write(aviHeader, AVI_HEADER_LEN); // space for header
        prepAviIndex(true);
        LOG_INF("Started time lapse file %s, duration %u mins, for %u frames",  TLname, tlDurationMins, requiredFrames);
        frameCntTL++; // to stop re-entering
      }
      // switch on light before capture frame if nightTime
#if INCLUDE_PERIPH
      if (nightTime && intervalCnt == intervalMark - (FPS / 2)) setLamp(lampLevel);
#endif
      if (intervalCnt > intervalMark) {
        // save this frame to time lapse avi
#if INCLUDE_PERIPH
        if (!lampNight) setLamp(0);
#endif
        uint8_t hdrBuff[CHUNK_HDR];
        uint32_t jpegSize = buildAviChunkHeader(hdrBuff, fb->len);
        tlFile.write(hdrBuff, CHUNK_HDR); // jpeg frame details
        tlFile.write(fb->buf, jpegSize);
        buildAviIdx(jpegSize, true, true); // save avi index for frame
        frameCntTL++;
        intervalCnt = 0;
        intervalMark = tlSecsBetweenFrames * FPS;  // recalc in case FPS changed
      }
      intervalCnt++;
      if (frameCntTL > requiredFrames) {
        // finish timelapse recording
        xSemaphoreTake(aviMutex, portMAX_DELAY);
        buildAviHdr(tlPlaybackFPS, fsizePtr, --frameCntTL, true);
        xSemaphoreGive(aviMutex);
        // add index
        finalizeAviIndex(frameCntTL, true);
        size_t idxLen = 0;
        do {
          idxLen = writeAviIndex(iSDbuffer, RAMSIZE, true);
          tlFile.write(iSDbuffer, idxLen);
        } while (idxLen > 0);
        // add header
        tlFile.seek(0, SeekSet); // start of file
        tlFile.write(aviHeader, AVI_HEADER_LEN);
        tlFile.close();
        STORAGE.rename(TLTEMP, TLname);
        frameCntTL = intervalCnt = 0;
        LOG_INF("Finished time lapse: %s", TLname);
#if INCLUDE_FTP_HFS
        if (autoUpload) fsStartTransfer(TLname); // Transfer it to remote ftp server if requested
#endif
      }
    }
  } else frameCntTL = intervalCnt = 0;
}

void keepFrame(camera_fb_t* fb) {
  // keep required frame for external server alert
  if (fb->len < maxAlertBuffSize && alertBuffer != NULL) {
    memcpy(alertBuffer, fb->buf, fb->len);
    alertBufferSize = fb->len;
  }
}

static void saveFrame(camera_fb_t* fb) {
  // save frame on SD card
  uint32_t fTime = millis();
  // add avi frame header using consolidated helper
  size_t jpegSize = buildAviChunkHeader(iSDbuffer + recordState.highPoint, fb->len);
  recordState.highPoint += CHUNK_HDR;
  if (recordState.highPoint >= RAMSIZE) {
    // marker overflows buffer
    recordState.highPoint -= RAMSIZE;
    aviFile.write(iSDbuffer, RAMSIZE);
    // push overflow to buffer start
    memcpy(iSDbuffer, iSDbuffer + RAMSIZE, recordState.highPoint);
  }
  // add frame content
  size_t jpegRemain = jpegSize;
  uint32_t wTime = millis();
  while (jpegRemain >= RAMSIZE - recordState.highPoint) {
    // write to SD when RAMSIZE is filled in buffer
    memcpy(iSDbuffer + recordState.highPoint, fb->buf + jpegSize - jpegRemain, RAMSIZE - recordState.highPoint);
    aviFile.write(iSDbuffer, RAMSIZE);
    jpegRemain -= RAMSIZE - recordState.highPoint;
    recordState.highPoint = 0;
  }
  wTime = millis() - wTime;
  recordState.wTimeTot += wTime;
  LOG_VRB("SD storage time %lu ms", wTime);
  // whats left or small frame
  memcpy(iSDbuffer + recordState.highPoint, fb->buf + jpegSize - jpegRemain, jpegRemain);
  recordState.highPoint += jpegRemain;

  buildAviIdx(jpegSize); // save avi index for frame
  recordState.vidSize += jpegSize + CHUNK_HDR;
  recordState.frameCnt++;
  fTime = millis() - fTime - wTime;
  recordState.fTimeTot += fTime;
  LOG_VRB("Frame processing time %lu ms", fTime);
  LOG_VRB("============================");
}

static bool closeAvi() {
  // closes the recorded file
  uint32_t vidDuration = millis() - recordState.startTime;
  if (vidDuration == 0) vidDuration = 1; // Guard against division by zero.
  uint32_t vidDurationSecs = lround(vidDuration / 1000.0f);
  logLine();
  LOG_VRB("Capture time %lu, min seconds: %u ", vidDurationSecs, minSeconds);

  recordState.cTime = millis();
  // write remaining frame content to SD
  aviFile.write(iSDbuffer, recordState.highPoint);
  size_t readLen = 0; // local variable shadows global, which is correct
  bool haveWav = false;
#if INCLUDE_AUDIO
  // add wav file if exists
  finishAudioRecord(true);
  haveWav = haveWavFile();
  if (haveWav) {
    do {
      readLen = writeWavFile(iSDbuffer, RAMSIZE);
      aviFile.write(iSDbuffer, readLen);
    } while (readLen > 0);
  }
#endif
  // save avi index
  finalizeAviIndex(recordState.frameCnt);
  do {
    readLen = writeAviIndex(iSDbuffer, RAMSIZE);
    if (readLen) aviFile.write(iSDbuffer, readLen);
  } while (readLen > 0);
  // save avi header at start of file
  float actualFPS = (1000.0f * (float)recordState.frameCnt) / ((float)vidDuration);
  uint8_t actualFPSint = (uint8_t)(lround(actualFPS));
  xSemaphoreTake(aviMutex, portMAX_DELAY);
  buildAviHdr(actualFPSint, fsizePtr, recordState.frameCnt);
  xSemaphoreGive(aviMutex);
  aviFile.seek(0, SeekSet); // start of file
  aviFile.write(aviHeader, AVI_HEADER_LEN);
  aviFile.close();
  LOG_VRB("Final SD storage time %lu ms", millis() - recordState.cTime);
  uint32_t hTime = millis();
#if INCLUDE_MQTT
  if (mqtt_active) {
    snprintf(jsonBuff, JSON_BUFF_LEN, "{\"RECORD\":\"OFF\", \"TIME\":\"%s\"}", esp_log_system_timestamp());
    mqttPublish(jsonBuff);
    mqttPublishPath("record", "off");
  }
#endif
  if (vidDurationSecs >= minSeconds) {
    // name file to include actual dateTime, FPS, duration, and frame count
    int alen = snprintf(aviFileName, FILE_NAME_LEN - 1, "%s_%s_%u_%lu%s%s%s.%s",
                        partName, frameData[fsizePtr].frameSizeStr, actualFPSint, vidDurationSecs,
                        haveWav ? "_S" : "", haveSrt ? "_M" : "", dashCamOn ? "_C" : "", AVI_EXT);
    if (alen > FILE_NAME_LEN - 1) LOG_WRN("file name truncated");
    STORAGE.rename(AVITEMP, aviFileName);
    LOG_VRB("AVI close time %lu ms", millis() - hTime);
    recordState.cTime = millis() - recordState.cTime;
#if INCLUDE_TELEM
    stopTelemetry(aviFileName);
#endif
    if (dashCamOn) forceRecord = true; // restart continuous recording
    else {
      // AVI stats
      LOG_INF("******** AVI recording stats ********");
      LOG_ALT("Recorded %s", aviFileName);
      LOG_INF("AVI duration: %lu secs", vidDurationSecs);
      LOG_INF("Number of frames: %u", recordState.frameCnt);
      vTaskDelay(pdMS_TO_TICKS(10)); // allow lower priority logging task to catch up
      LOG_INF("Required FPS: %u", FPS);
      LOG_INF("Actual FPS: %0.1f", actualFPS);
      LOG_INF("File size: %s", fmtSize(recordState.vidSize));
      vTaskDelay(pdMS_TO_TICKS(10));
      if (recordState.frameCnt > 0) {
        LOG_INF("Average frame length: %lu bytes", recordState.vidSize / recordState.frameCnt);
        LOG_INF("Average frame monitoring time: %lu ms", recordState.dTimeTot / recordState.frameCnt);
        LOG_INF("Average frame buffering time: %lu ms", recordState.fTimeTot / recordState.frameCnt);
        LOG_INF("Average frame storage time: %lu ms", recordState.wTimeTot / recordState.frameCnt);
        vTaskDelay(pdMS_TO_TICKS(10));
      }
      if (recordState.wTimeTot > 0) {
        LOG_INF("Average SD write speed: %lu kB/s", ((recordState.vidSize / recordState.wTimeTot) * 1000) / 1024);
      } else {
        LOG_INF("Average SD write speed: 0 kB/s");
      }
      LOG_INF("File open / completion times: %lu ms / %lu ms", recordState.oTime, recordState.cTime);
      uint32_t totalBusyTime = recordState.wTimeTot + recordState.fTimeTot + recordState.dTimeTot + recordState.oTime + recordState.cTime;
      if (vidDuration > 0) {
        LOG_INF("Busy: %lu%%", std::min(100 * totalBusyTime / vidDuration, (uint32_t)100));
      } else {
        LOG_INF("Busy: 0%%");
      }
      checkMemory();
      LOG_INF("*************************************");
      // send out notification of motion if requested
#if INCLUDE_SMTP
      if (smtpUse) {
        // send email with movement image
        char subjectMsg[100];
        snprintf(subjectMsg, sizeof(subjectMsg) - 1, "from %s, in file %s", hostName, aviFileName);
        emailAlert("Motion Alert", subjectMsg);
      } 
#endif
#if INCLUDE_TGRAM
      tgramAlert(aviFileName, "");
#endif
#if INCLUDE_FTP_HFS
      if (autoUpload) {
        if (deleteAfter) {
          // issue #380 - in case other files failed to transfer, do whole parent folder
          dateFormat(partName, sizeof(partName), true);
          fsStartTransfer(partName);
        } else fsStartTransfer(aviFileName); // transfer this file to remote ftp server
      }
#endif
    }
    if (!checkFreeStorage()) doRecording = forceRecord = false;
  } else {
    // delete too small files if exist
    STORAGE.remove(AVITEMP);
    LOG_INF("Insufficient capture duration: %lu secs", vidDurationSecs);
  }
  vTaskDelay(pdMS_TO_TICKS(50));
  LOG_CMD("#ER"); // notify browser of recording end
  return (vidDurationSecs >= minSeconds) ? true : false;
}

static bool processFrame() {
  bool res = true;
  uint32_t dTime = millis();

  // Use time-based recovery to prevent Task Watchdog Timer (TWDT) resets.
  constexpr uint32_t RECOVERY_INTERVAL_MS = 2000; // Wait 2000 milliseconds between recovery attempts.
  constexpr uint32_t MAX_RECOVERY_ATTEMPTS = 10;  // Stop recovery after 10 consecutive attempts.

  // Configurable rate limiting parameters for stall warnings.
  // Adjust STALL_LOG_INTERVAL_MS to change the minimum time between warnings.
  constexpr uint32_t STALL_LOG_INTERVAL_MS = 5000; 

  camera_fb_t* fb = esp_camera_fb_get();
  if (fb == NULL) {
    uint32_t currentTime = millis();

    // Limit recovery attempts to a specific time interval to prevent processor starvation.
    if (currentTime - motionState.lastRecoveryTime >= RECOVERY_INTERVAL_MS) {
      motionState.lastRecoveryTime = currentTime;
      motionState.recoveryAttempts++;

      if (motionState.recoveryAttempts <= MAX_RECOVERY_ATTEMPTS) {
        LOG_WRN("Camera fb_get returned NULL - attempting sensor recovery (attempt %u/%u)", 
                (unsigned int)motionState.recoveryAttempts, (unsigned int)MAX_RECOVERY_ATTEMPTS);
        
        sensor_t* s = esp_camera_sensor_get();
        if (s != NULL && s->reset != NULL) {
          s->reset(s);
          
          char fsizePtrStr[8] = {0}; // Increased buffer size and zero-initialized to prevent overflow.
          if (retrieveConfigVal("framesize", fsizePtrStr)) {
            int parsed_framesize = 0;
            const auto result = std::from_chars(fsizePtrStr, fsizePtrStr + sizeof(fsizePtrStr), parsed_framesize);
            if (result.ec == std::errc{} && parsed_framesize >= 0 && parsed_framesize <= 11) {
              s->set_framesize(s, static_cast<framesize_t>(parsed_framesize)); // Used static_cast for type safety.
            } else {
              s->set_framesize(s, FRAMESIZE_VGA); // Added explicit fallback on parse failure or out-of-bounds value.
            }
          } else {
            s->set_framesize(s, FRAMESIZE_VGA);
          }
        }
      } else {
        // Display an error log after maximum consecutive attempts.
        LOG_ERR("Camera fb_get failed %u times. Recovery limit reached. System requires hard reset.", 
                (unsigned int)motionState.recoveryAttempts);
      }
    }

    // Yield to the FreeRTOS Idle task to prevent TWDT reset during rapid NULL returns.
    vTaskDelay(pdMS_TO_TICKS(10));
    return false;
  }
  
  // Reset recovery counters when a valid frame is received.
  motionState.recoveryAttempts = 0;
  motionState.lastRecoveryTime = 0;

  if (fb->len == 0 || fb->len > maxFrameBuffSize) { // Replaced implicit boolean conversion with explicit zero check.
    LOG_WRN("Invalid camera frame length: %u (max: %u)", (unsigned int)fb->len, (unsigned int)maxFrameBuffSize);
    esp_camera_fb_return(fb);
    return false;
  }

  const bool frameRetained = retainCapturedFrame(fb);
  if (!frameRetained && millis() - motionState.lastFrameRefWarning >= 5000) {
    motionState.lastFrameRefWarning = millis();
    LOG_WRN("No shared-frame reference available; skipping live stream publication");
  }
  
  timeLapse(fb);

  for (int i = 0; i < vidStreams; i++) {
    if (i == 0 && dbgMotion) {
      // The motion debug stream uses motionJpeg rather than the camera JPEG.
      if (frameSemaphore[i] != NULL && xSemaphoreGive(frameSemaphore[i]) != pdPASS) {
        uint32_t currentTime = millis();
        if ((currentTime - motionState.lastStallLogTime >= STALL_LOG_INTERVAL_MS) || (motionState.lastStalledStream != i)) {
          motionState.lastStallLogTime = currentTime;
          motionState.lastStalledStream = i;
          LOG_VRB("Stream %d consumer stalled (semaphore full)", i);
        }
      }
    } else if (frameRetained) publishStreamFrame(i, fb);
  }
  
  if (doKeepFrame) {
    keepFrame(fb);
    doKeepFrame = false;
    if (frameReadySemaphore != NULL) {
      xSemaphoreGive(frameReadySemaphore); // Notify waiting task
    }
  }

  // Determine if it is time to check for motion change.
  uint8_t reasonMask = 0; // Bitmask to capture multiple trigger sources.
  bool prevMotion = motionState.haveMotion;
  
  // Determine if it is time to check for motion change.
  bool shouldMonitor = doRecording ? isCapturing.load(std::memory_order_relaxed) : !dbgMotion;
  
  if (doMonitor(shouldMonitor)) {
    if (useMotion && checkMotion(fb, isCapturing.load(std::memory_order_relaxed))) {
      reasonMask |= 1; // Use bitwise OR to accumulate camera motion trigger.
    }
    if (!useMotion) {
      checkMotion(fb, false, true); // Calculate light level only.
    }
#if INCLUDE_PERIPH
    if (pirUse && getPIRval()) {
      reasonMask |= 2; // Use bitwise OR to accumulate PIR motion trigger.
    }
#endif
#if INCLUDE_I2C && USE_MPU
    if (accelUse && checkAccelMove()) {
      reasonMask |= 4; // Use bitwise OR to accumulate accelerometer motion trigger.
    }
#endif
    motionState.haveMotion = (reasonMask != 0); // Simplified boolean assignment using explicit non-zero comparison.
  }

  // Process motion status.
  if (motionState.haveMotion && !prevMotion) {
    // Start of movement detection.
#if INCLUDE_PERIPH
    buzzerAlert(true); // Sound buzzer if enabled.
    if (lampAuto && nightTime) {
      setLamp(lampLevel);  // Turn on lamp if requested.
    }
#endif
  }
  
  if (!motionState.haveMotion) {
#if INCLUDE_PERIPH
    if (lampAuto) {
      setLamp(0); // Turn off lamp.
    }
    buzzerAlert(false); // Turn off buzzer if still on.
#endif
  }

  // Recording status.
  bool prevCapture = isCapturing.load(std::memory_order_relaxed);
  bool isCapturingNow = motionState.haveMotion || forceRecord;
  isCapturing.store(isCapturingNow, std::memory_order_relaxed);
  
  if (isCapturingNow && !prevCapture) {
    // New movement has occurred or record button pressed, start recording.
    stopPlaying("New recording started"); // Terminate any playback.
    stopPlayback.store(true, std::memory_order_relaxed); // Stop any subsequent playback.
    
    if (!dashCamOn) {
      // Updated logging to evaluate bitmask flags and display all active trigger sources.
      LOG_ALT("Capture started by %s%s%s%s", 
              (reasonMask == 0) ? "Button " : "", 
              (reasonMask & 1) ? "Camera " : "", 
              (reasonMask & 2) ? "PIR " : "", 
              (reasonMask & 4) ? "Accelerometer " : "");
    }
    
#if INCLUDE_MQTT
    if (mqtt_active) {
      snprintf(jsonBuff, JSON_BUFF_LEN, "{\"RECORD\":\"ON\", \"TIME\":\"%s\"}", esp_log_system_timestamp());
      mqttPublish(jsonBuff);
      mqttPublishPath("record", "on");
    }
#endif
    wsAsyncSendJson("ustatus", "\"showRecord\":1");
    openAvi();
  }

  if (isCapturingNow) {
    // Capture is ongoing.
    if (!dashCamOn) showProgress();
    if (recordState.frameCnt < frameLimit) {
      recordState.dTimeTot += (millis() - dTime);
      saveFrame(fb);
      if (recordState.frameCnt >= frameLimit) {
        // Stop saving frames for this AVI as limit reached.
        isCapturing.store(false, std::memory_order_relaxed);
        isCapturingNow = false;
        if (!dashCamOn) {
          logLine();
          LOG_WRN("Auto closed recording after %u frames", (unsigned int)frameLimit);
        }
      }
    }
#if INCLUDE_PERIPH
    if (buzzerUse && FPS > 0 && recordState.frameCnt >= (static_cast<uint32_t>(buzzerDuration) * static_cast<uint32_t>(FPS))) {
      buzzerAlert(false); // Turn off after given period.
    }
#endif
  }

  if (frameRetained) releaseCapturedFrame(fb);
  else esp_camera_fb_return(fb);
  
  if (!isCapturingNow && prevCapture) {
    // Finish recording (normal or forced).
    closeAvi();
    wsAsyncSendJson("ustatus", "\"showRecord\":0");
    stopPlayback.store(false, std::memory_order_relaxed); // Allow for playbacks.
  }
  return res;
}

static void captureTask(void* parameter) {
  // runs at period interval, but catches up if interval exceeded
  TickType_t lastWake = xTaskGetTickCount(); 
  while (true) {
    if (!isPlaying.load(std::memory_order_relaxed)) processFrame();
    const TickType_t period = pdMS_TO_TICKS(FPSinterval);
    vTaskDelayUntil(&lastWake, period);
  }
  vTaskDelete(NULL);
}

uint8_t setFPS(uint8_t val) {
  // change or retrieve FPS value
  if (val) {
    FPS = val;
    FPSinterval = 1000 / FPS;
  }
  return FPS;
}

uint8_t setFPSlookup(uint8_t val) {
  // set FPS from framesize lookup
  fsizePtr = val;
  return setFPS(frameData[fsizePtr].defaultFPS);
}

/********************** plackback AVI as MJPEG ***********************/

static fnameStruct extractMeta(const char* fname) {
  // extract FPS, duration, and frame count from avi filename
  fnameStruct fnameMeta = {0, 0, 0};
  char fnameStr[FILE_NAME_LEN];
  strlcpy(fnameStr, fname, sizeof(fnameStr)); // Replaced unsafe strcpy with bounded strlcpy.
  // replace all '_' with space for sscanf
  replaceChar(fnameStr, '_', ' ');
  int items = sscanf(fnameStr, "%*s %*s %*s %hhu %lu", &fnameMeta.recFPS, &fnameMeta.recDuration);
  if (items != 2) LOG_ERR("failed to parse %s, items %u", fname, items);
  return fnameMeta;
}

static void playbackFPS(const char* fname) {
  // extract meta data from filename to commence playback
  fnameStruct fnameMeta = extractMeta(fname);
  playbackState.recFPS = fnameMeta.recFPS;
  if (playbackState.recFPS < 1) playbackState.recFPS = 1;
  playbackState.recDuration = fnameMeta.recDuration;
  playbackState.recFPSinterval = 1000 / playbackState.recFPS;
}

static void readSD() {
  // read next cluster from SD for playback
  uint32_t rTime = millis();
  // read to interim dram before copying to psram
  playbackState.readLen = 0;
  if (!stopPlayback.load(std::memory_order_relaxed)) {
    playbackState.readLen = playbackFile.read(iSDbuffer + RAMSIZE + CHUNK_HDR, RAMSIZE);
    LOG_VRB("SD read time %lu ms", millis() - rTime);
  }
  playbackState.wTimeTot += millis() - rTime;
  xSemaphoreGive(readSemaphore); // signal that ready
}


void openSDfile(const char* streamFile) {
  // open selected file on SD for streaming
  if (stopPlayback.load(std::memory_order_relaxed)) LOG_WRN("Playback refused - capture in progress");
  else {
    stopPlaying("Already playing");
    strlcpy(aviFileName, streamFile, sizeof(aviFileName)); // Replaced unsafe strcpy with bounded strlcpy.
    LOG_INF("Playing %s", aviFileName);
    playbackFile = STORAGE.open(aviFileName, FILE_READ);
    playbackFile.seek(AVI_HEADER_LEN, SeekSet); // skip over header
    playbackFPS(aviFileName);
    isPlaying.store(true, std::memory_order_relaxed); // playback status
    doPlayback = true; // control playback
    readSD(); // prime playback task
  }
}

mjpegStruct getNextFrame(bool firstCall) {
  // get next cluster on demand when ready for opened avi
  mjpegStruct mjpegData = {0, 0, 0};
  const uint32_t dcVal = 0x63643030; // value of 00dc marker
  if (firstCall) {
    playbackState.sTime = millis();
    playbackState.hTime = millis();
    playbackState.remainingBuff = false;
    playbackState.completedPlayback = false;
    playbackState.frameCnt = 0;
    playbackState.remainingFrame = 0;
    playbackState.vidSize = 0;
    playbackState.buffOffset = 0;
    playbackState.wTimeTot = 1; // avoid divide by 0
    playbackState.fTimeTot = 1;
    playbackState.hTimeTot = 1;
    playbackState.tTimeTot = 1;
    playbackState.period = pdMS_TO_TICKS(playbackState.recFPSinterval);
    playbackState.lastWake = xTaskGetTickCount();
  }
  LOG_VRB("http send time %lu ms", millis() - playbackState.hTime);
  playbackState.hTimeTot += millis() - playbackState.hTime;
  uint32_t mTime = millis();
  if (!stopPlayback.load(std::memory_order_relaxed)) {
    // continue sending out frames
    if (!playbackState.remainingBuff) {
      // load more data from SD
      mTime = millis();
      // move final bytes to buffer start in case jpeg marker at end of buffer
      memcpy(iSDbuffer, iSDbuffer + RAMSIZE, CHUNK_HDR);
      xSemaphoreTake(readSemaphore, portMAX_DELAY); // wait for read from SD card completed
      playbackState.buffLen = playbackState.readLen;
      LOG_VRB("SD wait time %lu ms", millis() - mTime);
      playbackState.wTimeTot += millis() - mTime;
      mTime = millis();
      // overlap buffer by CHUNK_HDR to prevent jpeg marker being split between buffers
      memcpy(iSDbuffer + CHUNK_HDR, iSDbuffer + RAMSIZE + CHUNK_HDR, playbackState.buffLen); // load new cluster from double buffer
      LOG_VRB("memcpy took %lu ms for %u bytes", millis() - mTime, (unsigned int)playbackState.buffLen);
      playbackState.fTimeTot += millis() - mTime;
      playbackState.remainingBuff = true;
      if (playbackState.buffOffset > RAMSIZE) playbackState.buffOffset = 4; // special case, marker overlaps end of buffer
      else playbackState.buffOffset = playbackState.frameCnt ? 0 : CHUNK_HDR; // only before 1st frame
      xTaskNotifyGive(playbackHandle); // wake up task to get next cluster - sets readLen
    }
    mTime = millis();
    if (!playbackState.remainingFrame) {
      // at start of jpeg frame marker
      uint32_t inVal;
      memcpy(&inVal, iSDbuffer + playbackState.buffOffset, 4);
      if (inVal != dcVal) {
        // reached end of frames to stream
        mjpegData.buffLen = playbackState.buffOffset; // remainder of final jpeg
        mjpegData.buffOffset = 0; // from start of buff
        mjpegData.jpegSize = 0;
        stopPlayback.store(true, std::memory_order_relaxed);
        playbackState.completedPlayback = true;
        LOG_CMD("#SP"); // notify browser
        return mjpegData;
      } else {
        // get jpeg frame size
        uint32_t jpegSize;
        memcpy(&jpegSize, iSDbuffer + playbackState.buffOffset + 4, 4);
        playbackState.remainingFrame = jpegSize;
        playbackState.vidSize += jpegSize;
        playbackState.buffOffset += CHUNK_HDR; // skip over marker
        mjpegData.jpegSize = jpegSize; // signal start of jpeg to webServer
        mTime = millis();
        // wait for adjusted frame rate interval to continue
        vTaskDelayUntil(&playbackState.lastWake, playbackState.period);
        LOG_VRB("frame timer wait %lu ms", millis() - mTime);
        playbackState.tTimeTot += millis() - mTime;
        playbackState.frameCnt++;
        showProgress();
      }
    } else mjpegData.jpegSize = 0; // within frame
    // determine amount of data to send to webServer
    if (playbackState.buffOffset > RAMSIZE) mjpegData.buffLen = 0; // special case
    else mjpegData.buffLen = (playbackState.remainingFrame > playbackState.buffLen - playbackState.buffOffset) ? playbackState.buffLen - playbackState.buffOffset : playbackState.remainingFrame;
    mjpegData.buffOffset = playbackState.buffOffset; // from here
    playbackState.remainingFrame -= mjpegData.buffLen;
    playbackState.buffOffset += mjpegData.buffLen;
    if (playbackState.buffOffset >= playbackState.buffLen) playbackState.remainingBuff = false;
  } else {
    // finished, close SD file used for streaming
    playbackFile.close();
    logLine();
    if (!playbackState.completedPlayback) LOG_INF("Force close playback");
    uint32_t playDuration = (millis() - playbackState.sTime) / 1000;
    if (playDuration == 0) playDuration = 1; // Guard against division by zero.
    uint32_t totBusy = playbackState.wTimeTot + playbackState.fTimeTot + playbackState.hTimeTot;
    LOG_INF("******** AVI playback stats ********");
    LOG_INF("Playback %s", aviFileName);
    LOG_INF("Recorded FPS %u, duration %lu secs", playbackState.recFPS, playbackState.recDuration);
    if (playDuration > 0) {
      LOG_INF("Playback FPS %0.1f, duration %lu secs", (float)playbackState.frameCnt / playDuration, playDuration);
    } else {
      LOG_INF("Playback FPS 0.0, duration %lu secs", playDuration);
    }
    LOG_INF("Number of frames: %u", playbackState.frameCnt);
    vTaskDelay(pdMS_TO_TICKS(10)); // allow time for lower priority logging task to catch up
    if (playbackState.frameCnt > 0) {
      if (playbackState.wTimeTot > 0) {
        LOG_INF("Average SD read speed: %lu kB/s", ((playbackState.vidSize / playbackState.wTimeTot) * 1000) / 1024);
      } else {
        LOG_INF("Average SD read speed: 0 kB/s");
      }
      LOG_INF("Average frame SD read time: %lu ms", playbackState.wTimeTot / playbackState.frameCnt);
      LOG_INF("Average frame processing time: %lu ms", playbackState.fTimeTot / playbackState.frameCnt);
      LOG_INF("Average frame delay time: %lu ms", playbackState.tTimeTot / playbackState.frameCnt);
      LOG_INF("Average http send time: %lu ms", playbackState.hTimeTot / playbackState.frameCnt);
      uint32_t totalDuration = totBusy + playbackState.tTimeTot;
      if (totalDuration > 0) {
        LOG_INF("Busy: %lu%%", std::min(100 * totBusy / totalDuration, (uint32_t)100));
      } else {
        LOG_INF("Busy: 0%%");
      }
      vTaskDelay(pdMS_TO_TICKS(10));
    }
    checkMemory();
    LOG_INF("*************************************\n");
    stopPlayback.store(false, std::memory_order_relaxed);
    isPlaying.store(false, std::memory_order_relaxed);
    mjpegData.buffLen = mjpegData.buffOffset = 0; // signal end of jpeg
  }
  playbackState.hTime = millis();
  return mjpegData;
}

void stopPlaying(const char* reason) {
  if (isPlaying.load(std::memory_order_relaxed)) {
    // force stop any currently running playback
    stopPlayback.store(true, std::memory_order_relaxed);
    // wait till stopped cleanly, but prevent infinite loop
    uint32_t timeOut = millis();
    while (doPlayback && (millis() - timeOut < MAX_FRAME_WAIT)) {
      vTaskDelay(pdMS_TO_TICKS(10)); // Yield to prevent WDT reset
    }
    if (doPlayback) {
      // not yet closed, so force close
      doPlayback = false; // stop webserver playback
      xSemaphoreGive(readSemaphore); // Unblock any waiting read task
      vTaskDelay(pdMS_TO_TICKS(10)); // Reduced from 200ms to minimize jitter, sufficient for task switch
    }
    logLine();
    LOG_INF("Playback stopped: %s", reason);
    stopPlayback.store(false, std::memory_order_relaxed);
    isPlaying.store(false, std::memory_order_relaxed);
  }
}

static void playbackTask(void* parameter) {
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    readSD();
  }
  vTaskDelete(NULL);
}

/******************* Startup ********************/

static bool startSDtasks() {
  // tasks to manage SD card operation
  // set initial camera framesize and FPS from configs
  sensor_t * s = esp_camera_sensor_get();
  s->set_framesize(s, (framesize_t)fsizePtr);
  setFPS(FPS);
  xTaskCreateWithCaps(&playbackTask, "playbackTask", PLAYBACK_STACK_SIZE, NULL, PLAY_PRI, &playbackHandle, STACK_MEM);
  xTaskCreate(&captureTask, "captureTask", CAPTURE_STACK_SIZE, NULL, CAPTURE_PRI, &captureHandle);
  if (captureHandle == NULL) {
    // Usually insufficient memory
    snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Insufficient memory, remove optional features");
    LOG_WRN("%s", startupFailure);
    OTAprereq();
    return false;
  }
  debugMemory("startSDtasks");
  return true;
}

bool prepRecording() {
  // initialisation & prep for AVI capture
  readSemaphore = xSemaphoreCreateBinary();
  aviMutex = xSemaphoreCreateMutex();
  motionSemaphore = xSemaphoreCreateBinary();
  frameReadySemaphore = xSemaphoreCreateBinary(); // Initialize event-driven wait semaphore
  for (int i = 0; i < vidStreams; i++) frameSemaphore[i] = xSemaphoreCreateBinary();
  reloadConfigs(); // apply camera config
  if (!startSDtasks()) return false;
#if INCLUDE_TINYML
  LOG_INF("%sUsing TinyML", mlUse ? "" : "Not ");
#endif

  if ((fs::LittleFSFS*)&STORAGE == &LittleFS) {
    // prevent recording
    sdFreeSpaceMode = 0;
    sdMinCardFreeSpace = 0;
    doRecording = false;
    sdLog = false;
    useMotion = false;
    LOG_WRN("Recording disabled as no SD card");
  } else {
    LOG_INF("To record new AVI, do one of:");
    LOG_INF("- press Start Recording on web page");
#if INCLUDE_PERIPH
    if (pirUse) {
      LOG_INF("- attach PIR to pin %u", pirPin);
      LOG_INF("- raise pin %u to 3.3V", pirPin);
    }
#endif
#if INCLUDE_I2C
    if (accelUse) LOG_INF("- accelerometer movement");
#endif
    if (useMotion) LOG_INF("- move in front of camera");
  }
  logLine();
  debugMemory("prepRecording");
  return true;
}

bool waitForFrame() {
  // wait for kept frame to be available
  uint32_t startTime = millis();
  doKeepFrame = true;
  // Prefer event-driven wait with timeout to reduce jitter and CPU load
  if (frameReadySemaphore != NULL) {
    TickType_t timeoutTicks = pdMS_TO_TICKS(MAX_FRAME_WAIT);
    if (xSemaphoreTake(frameReadySemaphore, timeoutTicks) == pdTRUE) {
      if (alertBufferSize > 0) return true;
    }
  } else {
    // Safe fallback to polling delay if semaphore is unavailable
    while (doKeepFrame && (millis() - startTime < MAX_FRAME_WAIT)) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }
  
  if (!doKeepFrame && alertBufferSize > 0) return true;
  LOG_WRN("Unable to fetch image");
  return false;
}

void appShutdown() {
  timeLapse(NULL, true);
}

static void deleteTask(TaskHandle_t& thisTaskHandle) {
  // hangs if try deleting null thisTaskHandle
  if (thisTaskHandle != NULL) vTaskDelete(thisTaskHandle);
  thisTaskHandle = NULL;
}

void endTasks() {
  for (int i = 0; i < numStreams; i++) deleteTask(sustainHandle[i]);
  deleteTask(captureHandle);
  deleteTask(playbackHandle);
#if INCLUDE_TELEM
  deleteTask(telemetryHandle);
#endif
#if INCLUDE_PERIPH
  deleteTask(servoHandle);
  deleteTask(stickHandle);
#if INCLUDE_DS18B20
  deleteTask(DS18B20handle);
#endif
#endif
#if INCLUDE_SMTP
  deleteTask(emailHandle);
#endif
#if INCLUDE_FTP_HFS
  deleteTask(fsHandle);
#endif
#if INCLUDE_TGRAM
  deleteTask(telegramHandle);
#endif
#if INCLUDE_AUDIO
  deleteTask(audioHandle);
#endif
  deleteTask(statusCheckHandle);
    
  // Clean up semaphores to prevent resource leaks
  if (frameReadySemaphore != NULL) {
    vSemaphoreDelete(frameReadySemaphore);
    frameReadySemaphore = NULL;
  }
}

void OTAprereq() {
  // free up heap space, or crashes esp32
  doPlayback = forceRecord = false;
#if INCLUDE_PERIPH
  setStickTimer(false);
#endif
  stopPing();
  endTasks();
  esp_camera_deinit();
  vTaskDelay(pdMS_TO_TICKS(100));
}

#ifdef CAMERA_MODEL_DFRobot_FireBeetle2_ESP32S3
// This board has a configurable power supply
// Need to instal following library
#include "DFRobot_AXP313A.h" // https://github.com/cdjq/DFRobot_AXP313A
DFRobot_AXP313A axp;

static bool camPower() {
  int pwrRetry = 5;
  while (pwrRetry--) {
    if (axp.begin() == 0) {
      axp.enableCameraPower(axp.eOV2640);
      return true;
    } else vTaskDelay(pdMS_TO_TICKS(1000));
  }
  LOG_ERR("Failed to power up camera");
  return false;
}

#else

static bool camPower() {
  // dummy
  return true;
}
#endif

static esp_err_t changeXCLK(camera_config_t config) {
  // since the original setup doesnt create over 20MHz clock, we do it forcefully
  if (config.xclk_freq_hz <= 20 * OneMHz) return ESP_OK;
  esp_err_t res = ESP_OK;
  // Deinitialize the existing LEDC configuration
  ledc_stop(LEDC_LOW_SPEED_MODE, config.ledc_channel, 0);
  vTaskDelay(pdMS_TO_TICKS(5));
  // Configure the LEDC timer
  ledc_timer_config_t ledc_timer = {
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .duty_resolution = LEDC_TIMER_1_BIT,
    .timer_num = config.ledc_timer,
    .freq_hz = (uint32_t)config.xclk_freq_hz,
    .clk_cfg = LEDC_AUTO_CLK
  };
  res = ledc_timer_config(&ledc_timer);
  if (res != ESP_OK) {
    LOG_ERR("Failed to configure timer %s", espErrMsg(res));
    return res;
  }
  // Configure the LEDC channel
  ledc_channel_config_t ledc_channel = {
    .gpio_num = XCLK_GPIO_NUM,
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .channel = config.ledc_channel,
    .intr_type = LEDC_INTR_DISABLE,
    .timer_sel = config.ledc_timer,
    .duty = 1,  // 50% duty cycle for 1-bit resolution
    .hpoint = 0
  };
  res = ledc_channel_config(&ledc_channel);
  if (res != ESP_OK) {
    LOG_ERR("Failed to configure channel %s", espErrMsg(res));
    return res;
  }
  vTaskDelay(pdMS_TO_TICKS(200)); // base on datasheet, it needs < 300 ms for configuration to settle in. we just put 200ms. it doesnt hurt.
  return res;
}

bool initCam() {
  // initialise camera depending on model and board
  if (FRAMESIZE_INVALID != sizeof(frameData) / sizeof(frameData[0]))
    LOG_ERR("framesize_t entries %d != frameData entries %d", FRAMESIZE_INVALID, sizeof(frameData) / sizeof(frameData[0]));
  if (!camPower()) return false;
#if INCLUDE_I2C
  if (shareI2C(SIOD_GPIO_NUM, SIOC_GPIO_NUM)) {
    // if shared, set camera to use shared
    siodGpio = -1;
    siocGpio = -1;
  }
#endif

  // Cache PSRAM size to avoid multiple hardware/register reads
  const size_t psramSize = ESP.getPsramSize();

  // buffer sizing depends on psram size (2M, 4M or 8M)
  // FRAMESIZE_QSXGA = 1MB, FRAMESIZE_UXGA = 375KB (as JPEG)
  // Omnivision camera models
  maxFS = FRAMESIZE_SVGA; // 2M
  if (psramSize > 5 * ONEMEG) maxFS = FRAMESIZE_QSXGA; // 8M
  else if (psramSize > 3 * ONEMEG) maxFS = FRAMESIZE_UXGA; // 4M
#ifdef USE_PY260
  // PY260 camera has different frame sizes
  maxFS = (psramSize > 5 * ONEMEG) ? FRAMESIZE_5MP : FRAMESIZE_HD;
#endif
  
  // Cache frame data reference to avoid repeated array indexing
  const auto& frameInfo = frameData[maxFS];
  
  // define buffer size depending on maximum frame size available, esp32-camera/driver/cam_hal.c: cam_obj->recv_size
  // Use size_t to prevent integer overflow during multiplication
  size_t requiredBuffSize = static_cast<size_t>(frameInfo.frameWidth) * frameInfo.frameHeight / 5;
  maxFrameBuffSize = maxAlertBuffSize = requiredBuffSize;
  
  if (alertBuffer == NULL) {
    alertBuffer = psramFound() ? static_cast<uint8_t*>(ps_malloc(maxAlertBuffSize)) : static_cast<uint8_t*>(malloc(maxAlertBuffSize));
    if (alertBuffer == NULL) {
      LOG_ERR("Failed to allocate alertBuffer (%u bytes)", static_cast<unsigned int>(maxAlertBuffSize));
      snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Memory allocation failed for alert buffer");
      return false;
    }
  }
  
  LOG_INF("Max frame size for %s PSRAM is %s ", fmtSize(psramSize), frameInfo.frameSizeStr);

  // configure camera
  // Zero-initialize to prevent undefined behavior from garbage values in unassigned fields
  camera_config_t config = {0};
  config.ledc_channel = LEDC_CHANNEL_1;
  config.ledc_timer = LEDC_TIMER_1;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = siodGpio;
  config.pin_sccb_scl = siocGpio;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = xclkMhz * OneMHz;
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_LATEST;
  // init with high specs to pre-allocate larger buffers
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.frame_size = maxFS;
  config.jpeg_quality = 12;
  config.fb_count = CAMERA_FB_COUNT;
  config.sccb_i2c_port = 0; // using I2C 0. to be sure what port we are using.

#if defined(CAMERA_MODEL_ESP_EYE)
  pinMode(13, INPUT_PULLUP);
  pinMode(14, INPUT_PULLUP);
#endif

  // camera init
  esp_err_t err = ESP_FAIL;
  uint8_t retries = 2;
  while (retries && err != ESP_OK) {
    err = esp_camera_init(&config);
    if (err == ESP_OK) err = changeXCLK(config);
    if (err != ESP_OK) {
      // power cycle the camera, provided pin is connected
#if (defined(PWDN_GPIO_NUM)) && (PWDN_GPIO_NUM > -1) // both checks are needed. if send -1 to digitalWrite, it can cause crash.
      digitalWrite(PWDN_GPIO_NUM, 1);
      vTaskDelay(pdMS_TO_TICKS(100));
      digitalWrite(PWDN_GPIO_NUM, 0);
      vTaskDelay(pdMS_TO_TICKS(100));
#else
      vTaskDelay(pdMS_TO_TICKS(200));
#endif
      retries--;
    }
  }
  setLamp(DevStatus::STARTING, lampLevel);
  if (err != ESP_OK) {
    snprintf(saveFailure, SF_LEN, "Camera init error 0x%X:%s on %s", err, espErrMsg(err), CAM_BOARD); // Replaced unsafe sprintf with bounded snprintf.
  }
  return err == ESP_OK ? true : false;
}

bool prepCam() {
#if INCLUDE_DRONE
  // in drone mode, continuous dashcam recording is enabled
  // set dashcam recording option on
  timeLapseOn = useMotion = false;
  if (!dashCamOn) dashCamOn = 2; // apply default 2 minute recordings if not specified
  colorDepth = GRAYSCALE_BYTES;
#endif

  bool res = true;
  uint16_t PID = 0;
  sensor_t* s = esp_camera_sensor_get();
  if (s == NULL) snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Failed to access camera data on %s", CAM_BOARD);
  else {
    PID = s->id.PID;
    switch (PID) {
      case (OV2640_PID):
        strlcpy(camModel, "OV2640", sizeof(camModel)); // Replaced unsafe strcpy with bounded strlcpy.
        break;
      case (OV3660_PID):
        strlcpy(camModel, "OV3660", sizeof(camModel)); // Replaced unsafe strcpy with bounded strlcpy.
        break;
      case (OV5640_PID): {
        strlcpy(camModel, "OV5640", sizeof(camModel)); // Replaced unsafe strcpy with bounded strlcpy.
#if INCLUDE_AF
        // enable autofocus for OV5640 if equipped - see https://github.com/0015/ESP32-OV5640-AF
        ov5640AF.start(s);
        uint8_t res = ov5640AF.focusInit();
        if (res == 0) res = ov5640AF.autoFocusMode();
        if (res == 0) LOG_INF("OV5640 Auto Focus available");
        else LOG_WRN("OV5640 Auto Focus fail: %u", res);
#endif
        break;
      }
      case (MEGA_CCM_PID):
        strlcpy(camModel, "PY260", sizeof(camModel)); // Replaced unsafe strcpy with bounded strlcpy.
        break;
      default:
        // not recognised
        // 16 bytes is sufficient for "PID=0xXXXX\0", preventing buffer overflow
        snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Camera PID=0x%X not recognised", PID);
        res = false;
        break;
    }
    
    if (res) {
      // set frame size to configured value
      char fsizePtrStr[8] = {0}; // Standardized buffer size to prevent parsing overflow.
      if (retrieveConfigVal("framesize", fsizePtrStr)) {
        int parsed_size = 0;
        auto res = std::from_chars(fsizePtrStr, fsizePtrStr + sizeof(fsizePtrStr), parsed_size);
        if (res.ec == std::errc{} && res.ptr > fsizePtrStr) {
          if (parsed_size >= 0 && parsed_size < FRAMESIZE_INVALID) {
            s->set_framesize(s, static_cast<framesize_t>(parsed_size));
          } else {
            s->set_framesize(s, FRAMESIZE_VGA);
            LOG_WRN("Config framessize %d out of bounds, default to VGA", parsed_size);
          }
        } else {
          s->set_framesize(s, FRAMESIZE_VGA);
          LOG_WRN("Parse failed for config framesize, default to VGA");
        }
      } else {
        s->set_framesize(s, FRAMESIZE_VGA);
      }

      // model specific corrections
      if (PID == OV3660_PID) {
        // initial sensors are flipped vertically and colors are a bit saturated
        s->set_vflip(s, 1); // flip it back
        s->set_brightness(s, 1); // up the brightness just a bit
        s->set_saturation(s, -2); // lower the saturation
      }

  #if defined(CAMERA_MODEL_M5STACK_WIDE) || defined(CAMERA_MODEL_M5STACK_ESP32CAM)
      s->set_vflip(s, 1);
      s->set_hmirror(s, 1);
  #endif

  #if defined(CAMERA_MODEL_ESP32S3_EYE)
      s->set_vflip(s, 1);
  #endif
      res = true;
    }
    
    // check that camera data is accessible and allow sensor AEC/AWB to settle
    if (res) {
      // Discard first few frames to allow automatic exposure and white balance to settle.
      // OV2640 and similar sensors need ~1-2 seconds; 3 frames with small delays is effective.
      const uint8_t warmupFrames = 3;
      camera_fb_t* fb = NULL;
      
      for (uint8_t i = 0; i < warmupFrames; ++i) {
        fb = esp_camera_fb_get();
        if (fb != NULL) {
          esp_camera_fb_return(fb);
          fb = NULL;
          // Small delay to allow sensor ISP to adjust AEC/AWB
          vTaskDelay(pdMS_TO_TICKS(150));
        } else {
          LOG_WRN("Camera warmup frame %d failed to grab", i + 1);
          break; // If it fails, the final check will catch it
        }
      }

      // Final validation frame
      fb = esp_camera_fb_get();
      if (fb == NULL) {
        // usually a camera hardware / ribbon cable fault
        snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Camera model %s failed to get camera frame - check camera hardware", camModel);
        res = false;
      } else {
        esp_camera_fb_return(fb);
        fb = NULL;
        res = true;
        LOG_INF("Camera model %s ready @ %uMHz (AEC/AWB settled)", camModel, xclkMhz);
        if (timeLapseOn) dashCamOn = 0;
        if (dashCamOn) {
          timeLapseOn = useMotion = false; // disable timeLapse and motion recording
          // Cast to uint32_t to prevent potential integer overflow
          frameLimit = static_cast<uint32_t>(FPS) * dashCamOn * 60; // frameLimit is not changed if FPS later changed without restart
          if (frameLimit > maxFrames) {
            frameLimit = maxFrames;
            LOG_WRN("Max continuous recording time interval is %d mins", frameLimit / FPS / 60);
          } else {
            LOG_INF("Do continuous recording at %d min intervals", dashCamOn);
          }
          forceRecord = true;
        } else {
          frameLimit = maxFrames;
        }
      }
    }
  }
  debugMemory("prepCam");
  return res;
}

#else

// dummies
void appShutdown() {}
void OTAprereq() {}
uint8_t setFPSlookup(uint8_t val) {return 0;}

#endif // AUXILIARY
