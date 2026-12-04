// streamServer handles streaming, playback, file downloads
// each sustained activity uses a separate task if available
// - web streaming, playback, file downloads use task 0
// - video streaming uses task 1
// - audio streaming uses task 2
// - subtitle streaming uses task 3
//
// s60sc 2022 - 2025

#include "appGlobals.h"

#ifndef AUXILIARY

#include <lwip/sockets.h>
#include <errno.h>

// stream separator
#define STREAM_CONTENT_TYPE "multipart/x-mixed-replace;boundary=" BOUNDARY_VAL
#define JPEG_BOUNDARY "\r\n--" BOUNDARY_VAL "\r\n"
#define JPEG_TYPE "Content-Type: image/jpeg\r\nContent-Length: %10u\r\n\r\n"
// Increased to 128 to safely hold combined boundary and header.
#define HDR_BUF_LEN 128
#define END_WAIT 100

static bool forcePlayback = false; // browser playback status
bool streamVid = false;
bool streamAud = false;
bool streamSrt = false;
static bool isStreaming[MAX_STREAMS] = {false};
uint16_t sustainId = 0;
uint8_t numStreams = 1;
uint8_t vidStreams = 1;
int srtInterval = 1; // subtitle interval in secs

TaskHandle_t sustainHandle[MAX_STREAMS]; 
struct httpd_sustain_req_t {
  httpd_req_t* req = NULL;
  uint8_t taskNum; 
  char activity[16];
  bool inUse = false; 
};
httpd_sustain_req_t sustainReq[MAX_STREAMS];

// Event-driven wait semaphores to replace fixed delay polling loops
SemaphoreHandle_t audioReadySemaphore = NULL;
static SemaphoreHandle_t streamStopSemaphore[MAX_STREAMS] = {NULL};
static SemaphoreHandle_t taskFreeSemaphore[MAX_STREAMS] = {NULL};

static void showPlayback(httpd_req_t* req) {
  // output playback file to browser
  esp_err_t res = ESP_OK; 
  stopPlaying("Already playing");
  forcePlayback = true;
  if (STORAGE.exists(inFileName)) {
    if (stopPlayback.load(std::memory_order_relaxed)) LOG_WRN("Playback refused - capture in progress");
    else {
      LOG_INF("Playback enabled (SD file selected)");
      doPlayback = true;
    }
  } else LOG_WRN("File %s doesn't exist when Playback requested", inFileName);

  if (doPlayback) {
    // playback mjpeg from SD
    mjpegStruct mjpegData;
    
    // Output headers for playback request.
    // Prevent browser and proxy caching to avoid memory exhaustion.
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache, no-store, must-revalidate");
    httpd_resp_set_hdr(req, "Pragma", "no-cache");
    httpd_resp_set_hdr(req, "Expires", "0");
    // Ensure persistent connection for continuous chunked transfer.
    httpd_resp_set_hdr(req, "Connection", "keep-alive");
    // Complete CORS configuration for cross-origin video embedding.
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, OPTIONS");
    // Set the MIME type for MJPEG streaming.
    httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
    
    char hdrBuf[HDR_BUF_LEN];
    openSDfile(inFileName);
    mjpegData = getNextFrame(true);
    
    while (doPlayback) {
      size_t jpgLen = mjpegData.buffLen;
      size_t buffOffset = mjpegData.buffOffset;
      if (!jpgLen && !buffOffset) {
        // complete mjpeg playback streaming
        res = httpd_resp_sendstr_chunk(req, JPEG_BOUNDARY);
        doPlayback = false; 
      } else {
        if (jpgLen) {
          if (mjpegData.jpegSize) { // start of frame
            // Send combined MJPEG boundary and header.
            snprintf(hdrBuf, sizeof(hdrBuf), JPEG_BOUNDARY JPEG_TYPE, mjpegData.jpegSize);
            if (res == ESP_OK) res = httpd_resp_sendstr_chunk(req, hdrBuf);   
          } 
          // send buffer 
          if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char*)iSDbuffer+buffOffset, jpgLen);
        }
        if (res == ESP_OK) mjpegData = getNextFrame(); 
        else {
          // when browser closes playback get send error
          LOG_VRB("Playback aborted due to error: %s", espErrMsg(res));
          stopPlaying("Browser closed");
		  break; // Exit loop safely to prevent infinite loop on send error.
        }
      }
    }
    if (res == ESP_OK) httpd_resp_sendstr_chunk(req, NULL);
    sustainId = currEpoch;
  } 
  if (!doPlayback && forcePlayback) {
    // switch off playback on browser
    forcePlayback = false;
    wsAsyncSendJson("ustatus", "\"forcePlayback\":0");
  }
}

static void showStream(httpd_req_t* req, uint8_t taskNum) {
  // start live streaming to browser
  esp_err_t res = ESP_OK; 
  size_t jpgLen = 0;
  uint8_t* jpgBuf = NULL;
  uint32_t startTime = millis();
  uint32_t frameCnt = 0;
  uint32_t mjpegLen = 0;
  
  isStreaming[taskNum] = true;
  setStreamFrameActive(taskNum, true);
  if (!taskNum) {
    motionJpegLen = 0;
  }
  
  // Output headers for streaming request.
  // Prevent browser and proxy caching to avoid memory exhaustion.
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache, no-store, must-revalidate");
  httpd_resp_set_hdr(req, "Pragma", "no-cache");
  httpd_resp_set_hdr(req, "Expires", "0");
  // Ensure persistent connection for continuous chunked transfer.
  httpd_resp_set_hdr(req, "Connection", "keep-alive");
  // Complete CORS configuration for cross-origin video embedding.
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, OPTIONS");
  // Set the MIME type for MJPEG streaming.
  httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
  
  char hdrBuf[HDR_BUF_LEN];
  int sockfd = httpd_req_to_sockfd(req);
  uint32_t consecutiveTimeouts = 0;
  
  while (isStreaming[taskNum]) {
    // stream from camera at current frame rate
    if (xSemaphoreTake(frameSemaphore[taskNum], pdMS_TO_TICKS(MAX_FRAME_WAIT)) == pdFAIL) {
      consecutiveTimeouts++;

      // Check if client socket is still connected
      if (sockfd >= 0) {
        char probe;
        int r = recv(sockfd, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
          LOG_VRB("Stream client disconnected (sockfd %d, r=%d, errno=%d)", sockfd, r, errno);
          isStreaming[taskNum] = false;
          break;
        }
      }

      // If haven't received a frame for 10 consecutive timeouts (~12s)
      if (consecutiveTimeouts >= 10) {
        LOG_WRN("Stream task %u stalled: 10 consecutive frame timeouts, aborting stream", taskNum);
        isStreaming[taskNum] = false;
        break;
      }
      continue;
    }
    
    consecutiveTimeouts = 0;
    StreamFrame frame = {};
    const bool motionDebugStream = dbgMotion && !taskNum;
    
    if (motionDebugStream) {
      frame = getStreamFrame(taskNum);
      if (frame.owner != nullptr) releaseStreamFrame(taskNum, frame);
      // motion tracking stream on task 0 only, wait for new move mapping image
      if (xSemaphoreTake(motionSemaphore, pdMS_TO_TICKS(MAX_FRAME_WAIT)) == pdFAIL) {
        // Keep the frame notification pending until the motion JPEG is ready.
        xSemaphoreGive(frameSemaphore[taskNum]);
        // Safe minimal yield to prevent tight loop, not an arbitrary delay
        vTaskDelay(pdMS_TO_TICKS(1));
        continue;
      }
      
      // use image created by checkMotion()
      jpgLen = motionJpegLen;
      if (!jpgLen) {
        xSemaphoreGive(motionSemaphore);
        xSemaphoreGive(frameSemaphore[taskNum]);
        // Safe minimal yield to prevent tight loop
        vTaskDelay(pdMS_TO_TICKS(1));
        continue;
      }
      jpgBuf = motionJpeg;
    } else {
      frame = getStreamFrame(taskNum);
      if (frame.owner == nullptr) continue;
      if (frame.data == nullptr || !frame.size) {
        releaseStreamFrame(taskNum, frame);
        continue;
      }
      jpgLen = frame.size;
      jpgBuf = frame.data;
    }
    
    if (res == ESP_OK) {
      // Send combined MJPEG boundary and header.
      snprintf(hdrBuf, sizeof(hdrBuf), JPEG_BOUNDARY JPEG_TYPE, jpgLen);
      res = httpd_resp_sendstr_chunk(req, hdrBuf);
    }
    
    if (res == ESP_OK) {
      // Send image data.
      res = httpd_resp_send_chunk(req, (const char*)jpgBuf, jpgLen);
      frameCnt++;
    }
    
    mjpegLen += (uint32_t)jpgLen;
    
    if (res != ESP_OK) {
      // Get send error when browser closes stream or times out.
      LOG_VRB("Streaming aborted due to error: %s", espErrMsg(res));
      isStreaming[taskNum] = false;
      if (motionDebugStream) {
        xSemaphoreGive(motionSemaphore);
      } else releaseStreamFrame(taskNum, frame);
      break; // Exit loop safely.
    }
    if (motionDebugStream) {
      motionJpegLen = 0;
      xSemaphoreGive(motionSemaphore);
    } else releaseStreamFrame(taskNum, frame);
    jpgLen = 0;
  }
  
  setStreamFrameActive(taskNum, false);
  if (res == ESP_OK) {
    httpd_resp_sendstr_chunk(req, NULL);
  }
  
  uint32_t mjpegTime = millis() - startTime;
  float mjpegTimeF = (float)mjpegTime / 1000.0f; // seconds
  float fps = (mjpegTimeF > 0.0f) ? ((float)frameCnt / mjpegTimeF) : 0.0f;
  
  LOG_INF("MJPEG: %lu frames, total %s in %0.1fs @ %0.1ffps", 
          (unsigned long)frameCnt, fmtSize(mjpegLen), mjpegTimeF, fps);
}

static void audioStream(httpd_req_t* req, uint8_t taskNum) {
  // output WAV audio stream to remote NVR
#if INCLUDE_AUDIO
  if (micGain) {
    esp_err_t res = ESP_OK;
    httpd_resp_set_type(req, "audio/wav");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    isStreaming[taskNum] = true;
    uint32_t totalSamples = 0;
    audioBytes = WAV_HDR_LEN;
    updateWavHeader();
    while (isStreaming[taskNum]) {
      if (audioBytes) {
        totalSamples += audioBytes / 2; // 16 bit samples. Calculate before clearing audioBytes.
        res = httpd_resp_send_chunk(req, (const char*)audioBuffer, audioBytes); 
        audioBytes = 0;
      } else {
        // Event-driven wait for audio buffer to load, with safe fallback
        if (audioReadySemaphore != NULL) {
          // NOTE: The audio capture task/ISR must call xSemaphoreGive(audioReadySemaphore) 
          // (or xSemaphoreGiveFromISR) when new audio data is available to wake this task.
          xSemaphoreTake(audioReadySemaphore, pdMS_TO_TICKS(50));
        } else {
          delay(20); // Safe fallback: Allow time for buffer to load.
        }
      }
      if (res != ESP_OK) {
        isStreaming[taskNum] = false; // Client connection closed.
      }
    }
    audioBytes = 1; // stop loading of buffer
    if (res == ESP_OK) httpd_resp_sendstr_chunk(req, NULL);
    LOG_INF("WAV: sent %lu samples", totalSamples);
  } else LOG_WRN("No ESP mic defined or mic is off");
#else 
  httpd_resp_sendstr(req, NULL);
#endif
}

static void srtStream(httpd_req_t* req, uint8_t taskNum) {
  // generate subtitle entries for streaming, consisting of timestamp
  // plus telemetry data if telemetry enabled
  esp_err_t res = ESP_OK;
  isStreaming[taskNum] = true;
  httpd_resp_set_type(req, "text/plain");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*"); 
  int srtSeqNo = 0;
  uint32_t srtTime = 0;
  const uint32_t sampleInterval = 1000 * (srtInterval < 1 ? 1 : srtInterval);
  char srtHdr[100];
  char timeStr[10];
  while (isStreaming[taskNum]) {
    srtSeqNo++;
    uint32_t startTime = millis();
    formatElapsedTime(timeStr, srtTime, true);
    size_t srtPtr = sprintf(srtHdr, "%d\n%s --> ", srtSeqNo, timeStr);
    srtTime += sampleInterval;
    formatElapsedTime(timeStr, srtTime, true);
    srtPtr += sprintf(srtHdr + srtPtr, "%s\n", timeStr);
    time_t currEpoch = getEpoch();
    srtPtr += strftime(srtHdr + srtPtr, 12, "%H:%M:%S  ", localtime(&currEpoch));
    httpd_resp_send_chunk(req, (const char*)srtHdr, srtPtr);
#if INCLUDE_TELEM
    // add telemetry data 
    if (teleUse) {
      storeSensorData(true);
      if (srtBytes) res = httpd_resp_send_chunk(req, (const char*)srtBuffer, srtBytes);
      srtBytes = 0;
    }
#endif
    if (res == ESP_OK) res = httpd_resp_sendstr_chunk(req, "\n\n");
    if (res != ESP_OK) {
      isStreaming[taskNum] = false; // client connection closed
    } else {
      uint32_t remainingTime = sampleInterval - (millis() - startTime);
      if (remainingTime > 0 && isStreaming[taskNum]) {
        // Event-driven wait with timeout to allow immediate wakeup if streaming stops
        if (streamStopSemaphore[taskNum] != NULL) {
          xSemaphoreTake(streamStopSemaphore[taskNum], pdMS_TO_TICKS(remainingTime));
        } else {
          vTaskDelay(pdMS_TO_TICKS(remainingTime)); // Safe fallback
        }
      }
    }
  }
  if (res == ESP_OK) httpd_resp_sendstr_chunk(req, NULL);
  LOG_INF("SRT: sent %d subtitles", srtSeqNo);
}

void stopSustainTask(int taskId) {
  isStreaming[taskId] = false;
  if (taskId < vidStreams && frameSemaphore[taskId] != NULL) xSemaphoreGive(frameSemaphore[taskId]);
  
  // Wake up any task waiting on stream stop or task free
  if (taskId < MAX_STREAMS) {
    if (streamStopSemaphore[taskId] != NULL) xSemaphoreGive(streamStopSemaphore[taskId]);
    if (taskFreeSemaphore[taskId] != NULL) xSemaphoreGive(taskFreeSemaphore[taskId]);
  }
}

// Helper function to wait for a task to become free, replacing polling loops
static void waitForTaskFree(uint8_t taskNum) {
  if (taskFreeSemaphore[taskNum] != NULL) {
    xSemaphoreTake(taskFreeSemaphore[taskNum], pdMS_TO_TICKS(2000));
  } else {
    // Safe fallback to polling delay if semaphore is unavailable
    for (int w = 0; w < 40 && sustainReq[taskNum].inUse; w++) delay(50);
  }
}

static void sustainTask(void* p) {
  // process sustained http(s) requests as a separate task 
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint8_t i = *(uint8_t*)p; // identify task number
    if (i == 0) {
      if (!strcmp(sustainReq[i].activity, "download")) fileHandler(sustainReq[i].req, true); 
      else if (!strcmp(sustainReq[i].activity, "playback")) showPlayback(sustainReq[i].req);
      else if (!strcmp(sustainReq[i].activity, "stream")) showStream(sustainReq[i].req, i);
    } 
    else if (i == 1) showStream(sustainReq[i].req, i);
    else if (i == 2) audioStream(sustainReq[i].req, i);
    else if (i == 3) srtStream(sustainReq[i].req, i);
    // cleanup as request now complete on return
    if (httpd_req_async_handler_complete(sustainReq[i].req) != ESP_OK) LOG_ERR("Failed to free req for sustain task: %i", i);
    sustainReq[i].inUse = false; 
    // Notify any waiting handler that the task is now free
    if (taskFreeSemaphore[i] != NULL) xSemaphoreGive(taskFreeSemaphore[i]);
  }
  vTaskDelete(NULL);
}

void startSustainTasks() {
  // start httpd sustain tasks
  if (streamVid || rtspVideo) numStreams = vidStreams = 2;
  if (streamAud || rtspAudio) numStreams = 3;
  if (streamSrt || rtspSubtitles) numStreams = 4;
  if (numStreams > MAX_STREAMS) {
    LOG_WRN("numStreams %d exceeds MAX_STREAMS %d", numStreams, MAX_STREAMS);
    numStreams = MAX_STREAMS;
  }
  
  // Initialize event-driven wait semaphores
  for (int i = 0; i < MAX_STREAMS; i++) {
    if (streamStopSemaphore[i] == NULL) streamStopSemaphore[i] = xSemaphoreCreateBinary();
    if (taskFreeSemaphore[i] == NULL) taskFreeSemaphore[i] = xSemaphoreCreateBinary();
  }
  if (audioReadySemaphore == NULL) audioReadySemaphore = xSemaphoreCreateBinary();

  for (int i = 0; i < numStreams; i++) {
    sustainReq[i].taskNum = i; // so task knows its number
    if ((i == 1 && rtspVideo) || (i == 2 && rtspAudio) || (i == 3 && rtspSubtitles)) continue; // RTSP tasks created in rtsp.cpp
    uint16_t streamStackSize = i == 0 ? SUSTAIN0_STACK_SIZE : SUSTAINn_STACK_SIZE;
    xTaskCreateWithCaps(sustainTask, "sustainTask", streamStackSize, &sustainReq[i].taskNum, SUSTAIN_PRI, &sustainHandle[i], STACK_MEM);
  }
  
  LOG_INF("Started %d sustain tasks", numStreams);
  debugMemory("startSustainTasks");
}

esp_err_t appSpecificSustainHandler(httpd_req_t* req) {
  // first check if authentication is required & passed
  esp_err_t res = ESP_FAIL;
  if (checkAuth(req)) { 
    // handle long running request as separate task
    // obtain details from query string
	char variable[FILE_NAME_LEN]; // Local scope to prevent concurrent request corruption.
    char value[FILE_NAME_LEN];    // Local scope to prevent concurrent request corruption.
    if (extractQueryKeyVal(req, variable, value, sizeof(value)) == ESP_OK) {
      // playback, download, web streaming uses task 0
      // remote streaming eg video uses task 1, audio task 2, srt task 3
      uint8_t taskNum = 99;
      if (!strcmp(variable, "download")) taskNum = 0;
      else if (!strcmp(variable, "playback")) taskNum = 0;
      else if (!strcmp(variable, "stream")) taskNum = 0;
      else if (!strcmp(variable, "video") && !rtspVideo) taskNum = 1;
      else if (!strcmp(variable, "audio") && !rtspAudio) taskNum = 2;
      else if (!strcmp(variable, "srt") && !rtspSubtitles) taskNum = 3;
      if (taskNum < numStreams) {
        if (taskNum == 0) {
          if (req->method == HTTP_HEAD) { 
            // task check request from app web page
            if (sustainReq[taskNum].inUse) {
              // task not free, try stopping it for new stream
              if (!strcmp(variable, "stream")) {
                isStreaming[taskNum] = false;
                if (!taskNum) doPlayback = false; // only for task 0
                if (taskNum < vidStreams && frameSemaphore[taskNum] != NULL) xSemaphoreGive(frameSemaphore[taskNum]);
                waitForTaskFree(taskNum);
               }
            } 
            if (sustainReq[taskNum].inUse) {
              LOG_WRN("Task %d not free", taskNum);
              httpd_resp_set_status(req, "500 No free task");
            }
            else {
              sustainId = currEpoch; // task available
              res = ESP_OK;
            }
            httpd_resp_sendstr(req, NULL);
            return res;
          }
        } else {
          // stop remote streaming if currently active
          if (taskNum < MAX_STREAMS) {
            if (sustainReq[taskNum].inUse) {
              isStreaming[taskNum] = false;
              if (taskNum < vidStreams && frameSemaphore[taskNum] != NULL) xSemaphoreGive(frameSemaphore[taskNum]);
              waitForTaskFree(taskNum);
            }
          }
        }
            
        // action request if task available
        if (sustainReq[taskNum].inUse && taskNum == 0 && !strcmp(variable, "stream")) {
          // If task 0 is in use when starting new stream, allow up to 2 seconds for previous stream to release
          waitForTaskFree(taskNum);
        }
        if (!sustainReq[taskNum].inUse) {
          // make copy of request data and pass request to task indexed by request
          uint8_t i = taskNum;
          httpd_req_t* copy = NULL;
          if ((res = httpd_req_async_handler_begin(req, &copy)) != ESP_OK) {
            LOG_ERR("Failed to copy req for sustain task: %i", i);
            return res;
          }
		  sustainReq[i].inUse = true; // Set only after successful handler begin to prevent resource leak.
          sustainReq[i].req = copy;
          strncpy(sustainReq[i].activity, variable, sizeof(sustainReq[i].activity) - 1); 
          // activate relevant task
          xTaskNotifyGive(sustainHandle[i]);
          return ESP_OK;
        } else httpd_resp_set_status(req, "500 No free task");
      } else {
        if (taskNum < MAX_STREAMS) LOG_WRN("Task not created for stream: %s, numStreams %d", variable, numStreams);
        else LOG_WRN("Invalid: %s, as using RTSP", variable);
        httpd_resp_set_status(req, "400 Invalid url");
      }
    } else httpd_resp_set_status(req, "400 Bad URL");
    httpd_resp_sendstr(req, NULL);
  } 
  return res;
}

#else

// dummies
esp_err_t appSpecificSustainHandler(httpd_req_t* req) {return ESP_OK;}

#endif // AUXILIARY