// mjpeg2sd app specific functions
//
// Direct access (HTTP) URLs for NVR:
// - Video streaming: app_ip/sustain?video=1 
// - Audio streaming: app_ip/sustain?audio=1
// - Subtitle streaming: app_ip/sustain?srt=1
// - Stills: app_ip/control?still=1
//
// s60sc 2022 - 2026

#include "appGlobals.h"
#include <charconv> // Add for std::from_chars to enable safe, locale-independent integer parsing.
#include <cstring>

static char variable[FILE_NAME_LEN]; 
static char value[FILE_NAME_LEN];
static char alertCaption[100];
static bool alertReady = false;
static bool depthColor = true;
static bool devHub = false;

char AuxIP[MAX_IP_LEN];
bool useUart = false; 
int quality; // Variable to hold quality for RTSP frame
std::atomic<audioAction> THIS_ACTION = PASS_ACTION;
bool setGetNocturnal = false;

static void stopRC();

/************************ webServer callbacks *************************/

// Add compile-time MurmurHash3 function for safe string switching.
static constexpr uint32_t murmur3_scramble(uint32_t k) {
    k *= 0xcc9e2d51u;
    k = (k << 15u) | (k >> 17u);
    k *= 0x1b873593u;
    return k;
}

static constexpr uint32_t murmur3_32(const char* str) {
    uint32_t h = 0x9747b28cu; // Standard seed
    uint32_t k = 0u;
    uint32_t len = 0u;
    
    // Calculate string length at compile time.
    while (str[len] != '\0') {
        len++;
    }

    uint32_t i = 0u;
    // Process 4-byte blocks. Added (uint8_t) cast to prevent sign-extension issues with signed char.
    for (; i + 4u <= len; i += 4u) {
        k = (uint32_t)(uint8_t)str[i] | ((uint32_t)(uint8_t)str[i + 1u] << 8u) | 
            ((uint32_t)(uint8_t)str[i + 2u] << 16u) | ((uint32_t)(uint8_t)str[i + 3u] << 24u);
        h ^= murmur3_scramble(k);
        h = (h << 13u) | (h >> 19u);
        h = h * 5u + 0xe6546b64u;
    }

    // Process remaining bytes.
    k = 0u;
    uint32_t rem = len & 3u;
    if (rem >= 3u) k ^= (uint32_t)(uint8_t)str[i + 2u] << 16u;
    if (rem >= 2u) k ^= (uint32_t)(uint8_t)str[i + 1u] << 8u;
    if (rem >= 1u) {
        k ^= (uint32_t)(uint8_t)str[i];
        k = murmur3_scramble(k);
        h ^= k;
    }

    // Mix final hash value.
    h ^= len;
    h ^= h >> 16u;
    h *= 0x85ebca6bu;
    h ^= h >> 13u;
    h *= 0xc2b2ae35u;
    h ^= h >> 16u;

    return h;
}

bool updateAppStatus(const char* variable, const char* value, bool fromUser) {
  // update vars from browser input
  esp_err_t res = ESP_OK; 
  
  // Add null pointer check to prevent crashes on invalid input.
  if (variable == nullptr || value == nullptr) {
    return false;
  }

#ifndef AUXILIARY
  sensor_t* s = esp_camera_sensor_get();
#endif
  
  int intVal = 0; // Initialize to 0 to ensure safe default if parsing fails.
  float fltVal = 0.0f; // Initialize to 0.0f to ensure safe default if parsing fails.
  
  // Replace atoi with std::from_chars for safe, locale-independent integer parsing.
  std::from_chars(value, value + std::strlen(value), intVal);
  
  // Replace atof with strtof for safe, standard-compliant floating-point parsing.
  char* endPtr = nullptr;
  fltVal = strtof(value, &endPtr);

  // Replace linear if-else chain with O(1) average-time switch statement using MurmurHash3.
  switch (murmur3_32(variable)) {
    case murmur3_32("custom"):
      return true;

#ifndef AUXILIARY
    case murmur3_32("stopStream"):
      stopSustainTask(intVal);
      break;
    case murmur3_32("stopPlaying"):
      stopPlaying("User requested stop");
      break;
    case murmur3_32("minf"):
      minSeconds = intVal;
      break;
    case murmur3_32("motionVal"):
      motionVal = intVal;
      break;
    case murmur3_32("moveStartChecks"):
      moveStartChecks = intVal;
      break;
    case murmur3_32("moveStopSecs"):
      moveStopSecs = intVal;
      break;
    case murmur3_32("maxFrames"):
      maxFrames = intVal > 0 ? intVal : maxFrames;
      break;
    case murmur3_32("detectMotionFrames"):
      detectMotionFrames = intVal;
      break;
    case murmur3_32("detectNightFrames"):
      detectNightFrames = intVal;
      break;
    case murmur3_32("detectNumBands"):
      detectNumBands = intVal;
      break;
    case murmur3_32("detectStartBand"):
      detectStartBand = intVal;
      break;
    case murmur3_32("detectEndBand"):
      detectEndBand = intVal;
      break;
    case murmur3_32("detectChangeThreshold"):
      detectChangeThreshold = intVal;
      break;
    case murmur3_32("mlUse"):
      mlUse = (intVal != 0);
      break;
    case murmur3_32("mlProbability"):
      mlProbability = fltVal < 0.0f ? 0.0f : (fltVal > 1.0f ? 1.0f : fltVal); // Add 'f' suffix to prevent implicit double-to-float conversion.
      break;
    case murmur3_32("depthColor"): {
      depthColor = (intVal != 0);
      colorDepth = depthColor ? RGB888_BYTES : GRAYSCALE_BYTES;
      break;
    }
    case murmur3_32("enableMotion"):
      // Turn on/off motion detection 
      useMotion = (intVal != 0);
      LOG_INF("%s motion detection by camera", useMotion ? "Enabling" : "Disabling");
      break;
    case murmur3_32("timeLapseOn"):
      timeLapseOn = intVal;
      break;
    case murmur3_32("dashCamOn"):
      dashCamOn = intVal;
      if (dashCamOn == 0) forceRecord = false;
      break;
    case murmur3_32("tlSecsBetweenFrames"):
      tlSecsBetweenFrames = intVal;
      break;
    case murmur3_32("tlDurationMins"):
      tlDurationMins = intVal;
      break;
    case murmur3_32("tlPlaybackFPS"):
      tlPlaybackFPS = intVal;
      break;
    case murmur3_32("streamVid"):
      streamVid = (intVal != 0);
      break;
    case murmur3_32("streamAud"):
      streamAud = (intVal != 0);
      break;
    case murmur3_32("streamSrt"):
      streamSrt = (intVal != 0);
      break;
    case murmur3_32("lswitch"):
      nightSwitch = intVal;
      break;
#endif // AUXILIARY

#if INCLUDE_FTP_HFS
    case murmur3_32("upload"):
      fsStartTransfer(value);
      break;
#endif
#ifndef AUXILIARY
    case murmur3_32("delete"):
      stopPlayback.store(true, std::memory_order_relaxed);
      deleteFolderOrFile(value);
      break;
    case murmur3_32("record"):
      doRecording = (intVal != 0); 
      break;
    case murmur3_32("forceRecord"):
      forceRecord = (intVal != 0);
      break;
    case murmur3_32("dbgMotion"):
      // only enable show motion if motion detect enabled
      dbgMotion = (intVal != 0) && useMotion;
      doRecording = !dbgMotion;
      break;
    case murmur3_32("devHub"):
      devHub = (intVal != 0);
      break;
#endif
    case murmur3_32("lampPin"):
      lampPin = intVal;
      break;
    case murmur3_32("lampMode"):
      lampMode = intVal;
      break;
    case murmur3_32("lampLevel"):
      lampLevel = intVal;
      if (lampMode == 0) setLamp(lampLevel); // manual
      break;
    case murmur3_32("lampType"):
      lampType = intVal;
      lampAuto = lampNight = false;
      if (lampMode == 1) lampAuto = true; // lamp activated by motion detector device
      if (lampMode == 0) setLamp(lampLevel);
      else setLamp(0);
      break;
    case murmur3_32("lampActiveHi"):
      lampActiveHi = (intVal != 0);
      break;

  // peripherals
#if INCLUDE_PERIPH
    case murmur3_32("pirUse"):
      pirUse = (intVal != 0);
      break;
    case murmur3_32("relayPin"):
      relayPin = intVal;
      break;
    case murmur3_32("relayMode"):
      relayMode = (intVal != 0);
      break;
    case murmur3_32("relaySwitch"):
      digitalWrite(relayPin, intVal != 0 ? HIGH : LOW);
      break;
    case murmur3_32("SVactive"):
      SVactive = (intVal != 0);
      break;
    case murmur3_32("voltUse"):
      voltUse = (intVal != 0);
      break;
    case murmur3_32("pirPin"):
      pirPin = intVal;
      break;;
    case murmur3_32("servoPanPin"):
      servoPanPin = intVal;
      break;
    case murmur3_32("servoTiltPin"):
      servoTiltPin = intVal;
      break;
    case murmur3_32("voltPin"):
      voltPin = intVal;
      break;
    case murmur3_32("servoSteerPin"):
      servoSteerPin = intVal;
      break;
    case murmur3_32("servoDelay"):
      servoDelay = intVal;
      break;
    case murmur3_32("servoMinAngle"):
      servoMinAngle = intVal;
      break;
    case murmur3_32("servoMaxAngle"):
      servoMaxAngle = intVal;
      break;
    case murmur3_32("servoMinPulseWidth"):
      servoMinPulseWidth = intVal;
      break;
    case murmur3_32("servoMaxPulseWidth"):
      servoMaxPulseWidth = intVal;
      break;
    case murmur3_32("servoCenter"):
      servoCenter = intVal;
      break;
    case murmur3_32("voltDivider"):
      voltDivider = intVal;
      break;
    case murmur3_32("voltLow"):
      voltLow = fltVal;
      break;
    case murmur3_32("voltInterval"):
      voltInterval = intVal;
      break;
    case murmur3_32("buzzerUse"):
      buzzerUse = (intVal != 0);
      break;
    case murmur3_32("buzzerPin"):
      buzzerPin = intVal;
      break;
    case murmur3_32("buzzerDuration"):
      buzzerDuration = intVal;
      break;
    case murmur3_32("ds18b20Pin"):
      ds18b20Pin = intVal;
      break;
#endif

#if INCLUDE_I2C
    case murmur3_32("I2C0sda"):
      I2C0sda = intVal;
      break;
    case murmur3_32("I2C0scl"):
      I2C0scl = intVal;
      break;
    case murmur3_32("I2C1sda"):
      I2C1sda = intVal;
      break;
    case murmur3_32("I2C1scl"):
      I2C1scl = intVal;
      break;
    case murmur3_32("accelUse"):
      accelUse = (intVal != 0);
      break;
    case murmur3_32("accelDeg"):
      accelDeg = intVal;
      break;
#endif

#if INCLUDE_AUDIO
    case murmur3_32("micRem"):
      micRem = (intVal != 0);
      LOG_INF("Remote mic is %s", micRem ? "On" : "Off");
      if (micRem && !ampVol) LOG_WRN("Amp volume is off");
      break;
    case murmur3_32("spkrRem"):
      spkrRem = (intVal != 0);
      LOG_INF("Remote speaker is %s", spkrRem ? "On" : "Off");
      if (spkrRem && !micGain) LOG_WRN("Mic gain is off");
      break;
    case murmur3_32("micGain"):
      micGain = intVal;
      break;
    case murmur3_32("micSckPin"):
      micSckPin = intVal;
      break;
    case murmur3_32("micSWsPin"):
      micSWsPin = intVal;
      break;
    case murmur3_32("micSdPin"):
      micSdPin = intVal;
      break;
    case murmur3_32("ampVol"):
      ampVol = intVal;
      break;
    case murmur3_32("mampBckIo"):
      mampBckIo = intVal;
      break;
    case murmur3_32("mampSwsIo"):
      mampSwsIo = intVal;
      break;
    case murmur3_32("mampSdIo"):
      mampSdIo = intVal;
      break;
    case murmur3_32("AudActive"):
      AudActive = intVal;
      break;
#endif

#if INCLUDE_TELEM
    case murmur3_32("teleUse"):
      teleUse = (intVal != 0);
      break;
    case murmur3_32("teleInterval"):
      srtInterval = intVal;
      break;
#endif
    case murmur3_32("wakeUse"):
      wakeUse = (intVal != 0);
      break;
    case murmur3_32("wakePin"):
      wakePin = intVal;
      break;
    case murmur3_32("wakeLevel"):
      wakeLevel = intVal;
      break;

#if INCLUDE_MCPWM
    case murmur3_32("motorRevPin"):
      motorRevPin = intVal;
      break;
    case murmur3_32("motorFwdPin"):
      motorFwdPin = intVal;
      break;
    case murmur3_32("motorRevPinR"):
      motorRevPinR = intVal;
      break;
    case murmur3_32("motorFwdPinR"):
      motorFwdPinR = intVal;
      if (motorFwdPinR > 0) trackSteer = true; // use track steering if pin defined
      break;
    case murmur3_32("pwmFreq"):
      pwmFreq = intVal;
      break;
#endif

#ifndef AUXILIARY
    case murmur3_32("AuxIP"):
      strncpy(AuxIP, value, MAX_IP_LEN - 1);
      AuxIP[MAX_IP_LEN - 1] = '\0';
      break;
#endif

#if INCLUDE_PERIPH
    case murmur3_32("RCactive"): {
      RCactive = (intVal != 0);
#if INCLUDE_MCPWM
      useBDC = (useUart) ? false : (intVal != 0);
#endif
      break;
    }
    case murmur3_32("heartbeatRC"):
      heartbeatRC = intVal;
      break;
    case murmur3_32("maxSteerAngle"):
      maxSteerAngle = intVal;
      break;
    case murmur3_32("maxDutyCycle"):
      maxDutyCycle = intVal;
      break;
    case murmur3_32("minDutyCycle"):
      minDutyCycle = intVal;
      break;
    case murmur3_32("maxTurnSpeed"):
      maxTurnSpeed = intVal;
      break;
    case murmur3_32("allowReverse"):
      allowReverse = (intVal != 0);
      break;
    case murmur3_32("autoControl"):
      autoControl = (intVal != 0);
      break;
    case murmur3_32("waitTime"):
      waitTime = intVal;
      break;
    case murmur3_32("lightsRCpin"):
      lightsRCpin = intVal;
      break;
    case murmur3_32("stickUse"):
      stickUse = (intVal != 0);
      break;
    case murmur3_32("stickXpin"):
      stickXpin = intVal;
      break;
    case murmur3_32("stickYpin"):
      stickYpin = intVal;
      break;
    case murmur3_32("stickzPushPin"):
      stickzPushPin = intVal;
      break;
#endif // INCLUDE_PERIPH

#if (INCLUDE_PGRAM && INCLUDE_PERIPH)
    case murmur3_32("stepIN1pin"):
      if (intVal >= 0) setStepperPin(static_cast<uint8_t>(intVal), 0); // Add bounds check and static_cast to prevent negative value wrapping.
      break;
    case murmur3_32("stepIN2pin"):
      if (intVal >= 0) setStepperPin(static_cast<uint8_t>(intVal), 1);
      break;
    case murmur3_32("stepIN3pin"):
      if (intVal >= 0) setStepperPin(static_cast<uint8_t>(intVal), 2);
      break;
    case murmur3_32("stepIN4pin"):
      if (intVal >= 0) setStepperPin(static_cast<uint8_t>(intVal), 3);
      break;
    case murmur3_32("PGactive"):
      PGactive = stepperUse = (intVal != 0);
      if (PGactive) setLamp(0);
      break;
    case murmur3_32("numberOfPhotos"):
      numberOfPhotos = intVal;
      break;
    case murmur3_32("gearing"):
      gearing = fltVal;
      break;
    case murmur3_32("RPM"):
      tRPM = intVal;
      break;
    case murmur3_32("clockwise"):
      clockWise = (intVal != 0);
      break;
    case murmur3_32("timeForPhoto"):
      timeForPhoto = intVal;
      break;
    case murmur3_32("timeForFocus"):
      timeForFocus = intVal;
      break;
    case murmur3_32("pinShutter"):
      pinShutter = intVal;
      break;
    case murmur3_32("pinFocus"):
      pinFocus = intVal;
      break;
    case murmur3_32("extCam"):
      extCam = (intVal != 0);
      break;
#endif

#if INCLUDE_EXTHB
    // External Heartbeat
    case murmur3_32("external_heartbeat_active"):
      external_heartbeat_active = (intVal != 0);
      break;
    case murmur3_32("external_heartbeat_domain"):
      snprintf(external_heartbeat_domain, MAX_HOST_LEN, "%s", value);
      external_heartbeat_domain[MAX_HOST_LEN - 1] = '\0';
      break;
    case murmur3_32("external_heartbeat_uri"):
      snprintf(external_heartbeat_uri, FILE_NAME_LEN, "%s", value);
      external_heartbeat_uri[FILE_NAME_LEN - 1] = '\0';
      break;
    case murmur3_32("external_heartbeat_port"):
      external_heartbeat_port = intVal;
      break;
    case murmur3_32("external_heartbeat_token"):
      snprintf(external_heartbeat_token, EXTHB_LEN, "%s", value);
      external_heartbeat_token[EXTHB_LEN - 1] = '\0';
      break;
#endif
#if INCLUDE_UART
    case murmur3_32("useUart"):
      useUart = (intVal != 0);
      break;
    case murmur3_32("uartTxdPin"):
      uartTxdPin = intVal;
      break;
    case murmur3_32("uartRxdPin"):
      uartRxdPin = intVal;
      break;
#endif

#ifndef AUXILIARY
    // camera settings
    case murmur3_32("xclkMhz"):
      xclkMhz = intVal;
      break;
    case murmur3_32("framesize"): {
      // Prevent out-of-bounds array read in frameData by validating intVal before logging or assignment.
      if (intVal < 0 || intVal > maxFS) {
        if (fromUser) {
          LOG_WRN("Frame size %d is invalid or too large for PSRAM", intVal);
        }
      } else {
        fsizePtr = intVal;
        if (fsizePtr > FRAMESIZE_SXGA) {
          LOG_WRN("Motion detection not available as frame size %s too large", frameData[fsizePtr].frameSizeStr);
        }

        if (s) {
          res = s->set_framesize(s, static_cast<framesize_t>(fsizePtr));
          if (res == ESP_OK) {
            // update default FPS for this frame size
            if (playbackHandle != NULL) {
              setFPSlookup(fsizePtr);
              char fpsStr[8];
              snprintf(fpsStr, sizeof(fpsStr), "%u", FPS);
              updateConfigVect("fps", fpsStr);
            }
          }
        }
      }
      break;
    }
    case murmur3_32("fps"):
      FPS = intVal;
      if (playbackHandle != NULL) setFPS(FPS);
      break;
    
    // The following camera settings require a valid sensor pointer (s).
    // If (s) is null, return false to match original fallback behavior.
    case murmur3_32("quality"):
      if (s) { res = s->set_quality(s, intVal); if (res == ESP_OK) quality = intVal; } else { return false; }
      break;
    case murmur3_32("contrast"):
      if (s) res = s->set_contrast(s, intVal); else return false;
      break;
    case murmur3_32("brightness"):
      if (s) res = s->set_brightness(s, intVal); else return false;
      break;
    case murmur3_32("saturation"):
      if (s) res = s->set_saturation(s, intVal); else return false;
      break;
    case murmur3_32("denoise"):
      if (s) res = s->set_denoise(s, intVal); else return false;
      break;
    case murmur3_32("sharpness"):
      if (s) res = s->set_sharpness(s, intVal); else return false;
      break;
    case murmur3_32("gainceiling"):
      if (s) res = s->set_gainceiling(s, static_cast<gainceiling_t>(intVal)); else return false;
      break;
    case murmur3_32("colorbar"):
      if (s) res = s->set_colorbar(s, intVal); else return false;
      break;
    case murmur3_32("awb"):
      if (s) res = s->set_whitebal(s, intVal); else return false;
      break;
    case murmur3_32("agc"):
      if (s) res = s->set_gain_ctrl(s, intVal); else return false;
      break;
    case murmur3_32("aec"):
      if (s) res = s->set_exposure_ctrl(s, intVal); else return false;
      break;
    case murmur3_32("hmirror"):
      if (s) res = s->set_hmirror(s, intVal); else return false;
      break;
    case murmur3_32("vflip"):
      if (s) res = s->set_vflip(s, intVal); else return false;
      break;
    case murmur3_32("awb_gain"):
      if (s) res = s->set_awb_gain(s, intVal); else return false;
      break;
    case murmur3_32("agc_gain"):
      if (s) res = s->set_agc_gain(s, intVal); else return false;
      break;
    case murmur3_32("aec_value"):
      if (s) res = s->set_aec_value(s, intVal); else return false;
      break;
    case murmur3_32("aec2"):
      if (s) res = s->set_aec2(s, intVal); else return false;
      break;
    case murmur3_32("dcw"):
      if (s) res = s->set_dcw(s, intVal); else return false;
      break;
    case murmur3_32("bpc"):
      if (s) res = s->set_bpc(s, intVal); else return false;
      break;
    case murmur3_32("wpc"):
      if (s) res = s->set_wpc(s, intVal); else return false;
      break;
    case murmur3_32("raw_gma"):
      if (s) res = s->set_raw_gma(s, intVal); else return false;
      break;
    case murmur3_32("lenc"):
      if (s) res = s->set_lenc(s, intVal); else return false;
      break;
    case murmur3_32("special_effect"):
      if (s) res = s->set_special_effect(s, intVal); else return false;
      break;
    case murmur3_32("wb_mode"):
      if (s) res = s->set_wb_mode(s, intVal); else return false;
      break;
    case murmur3_32("ae_level"):
      if (s) res = s->set_ae_level(s, intVal); else return false;
      break;
#endif // AUXILIARY

    default:
      return false;
  }
  
  if (res != ESP_OK && fromUser) {
    LOG_WRN("Value %d for setting %s not supported for camera type %s", intVal, variable, camModel);
  }
  return true;
}

static bool extractKeyVal(const char* wsMsg) {
  // extract key 
  strncpy(variable, wsMsg, FILE_NAME_LEN - 1); 
  variable[FILE_NAME_LEN - 1] = 0;
  char* endPtr = strchr(variable, '=');
  if (endPtr != NULL) {
    *endPtr = 0; // split variable into 2 strings, first is key name
    strncpy(value, endPtr + 1, FILE_NAME_LEN - 1); // value is now second part of string
    value[FILE_NAME_LEN - 1] = 0; // ensure null termination
    return true;
  } else LOG_ERR("Invalid query string: %s", (char*)wsMsg);
  return false;
} 

esp_err_t appSpecificWebHandler(httpd_req_t *req, const char* variable, const char* value) {
  // update handling requiring response specific to mjpeg2sd
#ifndef AUXILIARY
  if (!strcmp(variable, "sfile")) {
    // get folders / files on SD, save received filename if has required extension
    strncpy(inFileName, value, IN_FILE_NAME_LEN - 1);
    inFileName[IN_FILE_NAME_LEN - 1] = 0;    
    if (!forceRecord) doPlayback = listDir(inFileName, jsonBuff, JSON_BUFF_LEN, AVI_EXT); // browser control
    else strcpy(jsonBuff, "{}");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, jsonBuff);
  } 
  else if (!strcmp(variable, "updateFPS")) {
    // requires response with updated default fps
    sprintf(jsonBuff, "{\"fps\":\"%u\"}", setFPSlookup(fsizePtr));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, jsonBuff);
  } 
  else if (!strcmp(variable, "still") || !strcmp(variable, "hub")) {
    // send single jpeg to browser (local or hub)
    uint32_t startTime = millis();
    if (waitForFrame()) {
      httpd_resp_set_type(req, "image/jpeg");
      httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
      size_t remaining = alertBufferSize;
      const char* p = (const char*)alertBuffer;
      esp_err_t sendRes = ESP_OK;
      while (remaining > 0) {
        size_t toSend = std::min(remaining, (size_t)1024);
        sendRes = httpd_resp_send_chunk(req, p, toSend);
        if (sendRes != ESP_OK) break;
        p += toSend;
        remaining -= toSend;
      }
      if (sendRes == ESP_OK) httpd_resp_sendstr_chunk(req, NULL);
      uint32_t jpegTime = millis() - startTime;
      LOG_INF("JPEG: %uB in %lums", alertBufferSize, jpegTime);
      alertBufferSize = 0;
    } else {
      httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to capture still");
    }
  } 
  else if (!strcmp(variable, "formatsd")) {
    if (formatSDcard()) doRestart("user requested format of SD card");
  } 
  else return ESP_FAIL;
#else
  return ESP_FAIL;
#endif
  return ESP_OK;
}

static bool setPeripheral(char cmd, int controlVal, bool fromUart) {
  bool res = true;
#if INCLUDE_PERIPH
  // send to auxiliary if connected in case peripheral is remote
  if (!fromUart) auxPeriphSend(cmd, controlVal, false);
#endif
  switch (cmd) {
#if INCLUDE_MCPWM
    case 'M': 
      // motor speed
      if (trackSteer) trackSteeering(controlVal, false);
      else motorSpeed(controlVal); 
    break;
    case 'D':
      // steering
      if (trackSteer) trackSteeering(controlVal, true);
      else setSteering(controlVal);
    break;
#endif
#if INCLUDE_PERIPH
    case 'L':
      // lights
      setLightsRC((bool)controlVal);
    break;
    case 'P':
      // camera pan servo
      setCamPan(controlVal);
    break;
    case 'T':
      // camera tilt servo
      setCamTilt(controlVal);
    break;
    case 'I':
      // PIR input
      pirVal = (bool)controlVal;
    break;
#endif
#if INCLUDE_PGRAM
    case 'G':
      // photogrammetry control
      takePhotos(bool(controlVal));
    break;
#endif
    case 'K': 
      // cam browser conn closed
#ifdef AUXILIARY
      if (fromUart) 
#endif
        stopRC();
    break;
    default:
      res = false;
    break;
  }
  return res;
}

static int getPeripheral(const char cmd) {
  int controlVal = 0;
#if INCLUDE_PERIPH
  if (cmd == 'I') controlVal = (int)getPIRval();
#endif
  return controlVal;
}

void appSpecificWsHandler(const char* wsMsg) {
  // browser message from web socket 
  int wsLen = strlen(wsMsg) - 1;
  char cmd = (char)wsMsg[0]; // C, D, F, G, H, I, K, L, M, P, S, T, U, X 
  int controlVal = atoi(wsMsg + 1); // skip first char
  switch (cmd) {
    case 'X':
#if INCLUDE_AUDIO
      // stop remote mic stream
      stopAudio.store(true, std::memory_order_relaxed);
#endif
    break;
    case 'C': 
      // control request
      if (extractKeyVal(wsMsg + 1)) updateStatus(variable, value);
    break;
    case 'S': 
      // status request
      buildJsonString(wsLen); // required config number 
      LOG_RAW("%s\n", jsonBuff);
    break;
    case 'U': 
      // update or control request
      memcpy(jsonBuff, wsMsg + 1, wsLen); // remove 'U'
      parseJson(wsLen);
    break;
    case 'H': 
      // browser keepalive heartbeat
      heartBeatDone = true;
    break;
    case 'K': 
      // kill websocket connection
      killSocket();
    break;
    default:
      if (!setPeripheral(cmd, controlVal, false)) LOG_WRN("unknown command %s", wsMsg);
    break;
  }
}

void appSpecificWsBinHandler(uint8_t* wsMsg, size_t wsMsgLen) {
#if INCLUDE_AUDIO
  browserMicInput(wsMsg, wsMsgLen);
#endif
}

char* buildAppJsonString(bool filter) {
  // build app specific part of json string
  char* p = jsonBuff + 1;
#ifndef AUXILIARY
  p += sprintf(p, "\"llevel\":%u,", lightLevel);
  p += sprintf(p, "\"night\":%s,", nightTime ? "\"Yes\"" : "\"No\"");
  float aTemp = readTemperature(true);
  if (aTemp > -127.0f) p += sprintf(p, "\"atemp\":\"%0.1f\",", aTemp);
  else p += sprintf(p, "\"atemp\":\"n/a\",");
  float currentVoltage = readVoltage();
  if (currentVoltage < 0) p += sprintf(p, "\"battv\":\"n/a\",");
  else p += sprintf(p, "\"battv\":\"%0.1fV\",", currentVoltage);
  p += sprintf(p, "\"camModel\":\"%s\",", camModel);
#if INCLUDE_PERIPH
  p += sprintf(p, "\"SVactive\":\"%d\",", SVactive);
 #if INCLUDE_AUDIO
  p += sprintf(p, "\"AudActive\":\"%d\",", AudActive);
 #endif
 #if (INCLUDE_PGRAM)
  p += sprintf(p, "\"PGactive\":\"%d\",", PGactive);
 #endif
#endif
#if INCLUDE_MCPWM
  p += sprintf(p, "\"maxSteerAngle\":\"%d\",", maxSteerAngle);
  p += sprintf(p, "\"maxDutyCycle\":\"%d\",", maxDutyCycle);
  p += sprintf(p, "\"minDutyCycle\":\"%d\",", minDutyCycle);
  p += sprintf(p, "\"allowReverse\":\"%d\",", allowReverse);
  p += sprintf(p, "\"autoControl\":\"%d\",", autoControl);
  p += sprintf(p, "\"waitTime\":\"%d\",", waitTime);
  p += sprintf(p, "\"RCactive\":\"%d\",", RCactive);
  p += sprintf(p, "\"heartbeatRC\":\"%d\",", heartbeatRC);
#endif
  p += sprintf(p, "\"sustainId\":\"%u\",", sustainId);
  // Extend info
  uint8_t cardType = 99; // not MMC
  if ((fs::SDMMCFS*)&STORAGE == &SD_MMC) cardType = SD_MMC.cardType();
  if (cardType == CARD_NONE) p += sprintf(p, "\"card\":\"%s\",", "NO card");
  else {
    if (!filter) {
      if (cardType == CARD_MMC) p += sprintf(p, "\"card\":\"%s\",", "MMC");
      else if (cardType == CARD_SD) p += sprintf(p, "\"card\":\"%s\",", "SDSC");
      else if (cardType == CARD_SDHC) p += sprintf(p, "\"card\":\"%s\",", "SDHC");
      else if (cardType == 99) p += sprintf(p, "\"card\":\"%s\",", "LittleFS");
    }
    if ((fs::SDMMCFS*)&STORAGE == &SD_MMC) p += sprintf(p, "\"card_size\":\"%s\",", fmtSize(SD_MMC.cardSize()));
    p += sprintf(p, "\"used_bytes\":\"%s\",", fmtSize(STORAGE.usedBytes()));
    p += sprintf(p, "\"free_bytes\":\"%s\",", fmtSize(STORAGE.totalBytes() - STORAGE.usedBytes()));
    p += sprintf(p, "\"total_bytes\":\"%s\",", fmtSize(STORAGE.totalBytes()));
  }
  p += sprintf(p, "\"free_psram\":\"%s\",", fmtSize(ESP.getFreePsram()));
  //p += sprintf(p, "\"vcc\":\"%i V\",", ESP.getVcc() / 1023.0F; );
#endif // AUXILIARY
  return p;
}

#if INCLUDE_DRONE

enum DS4button : uint8_t { CMD_NONE = 0,
  CMD_LEFT, CMD_RIGHT, CMD_UP, CMD_DOWN,  // dpad
  CMD_SQUARE_X, CMD_CROSS_A, CMD_CIRCLE_B, CMD_TRIANGLE_Y, CMD_SHARE_VIEW, CMD_OPTIONS_MENU, // face
  CMD_L1_LB, CMD_R1_RB, CMD_L2_LT, CMD_R2_RT,  // triggers
  CMD_LEFT_STICK, CMD_RIGHT_STICK, CMD_L3, CMD_R3, // thumbsticks
  CMD_COUNT  // keep last, not sent
};

void appControllerCommand(const AppControllerPacket &p) {
  // app specific command handler for DS4 inputs
#ifdef ESPNOW_SENDER
  espNowCommand(p);
#else
  // forward DS4 command over uart to drone controller
  if (p.button == CMD_R3 && p.state) {} // cam record on / off
  else if (p.button == CMD_L3 && p.state) {} // cam LED on / off
  else if (useUart) {
    if (!uartTxPayload((uint8_t*)&p, sizeof(p))) LOG_WRN("Failed to send button %c over UART", p.button);
  }
  showControllerCommand(p);
#endif // ESPNOW_SENDER
}

#ifdef ESPNOW_RECEIVER
void espNowLinkLost() {
  // Called when no packet (including heartbeat) arrived for HEARTBEAT_TIMEOUT.
  LOG_WRN("ESP-NOW link down");
  releaseDS4inputs();
}

void espNowLinkRestored() {
  LOG_INF("ESP-NOW link up");
}

#endif // ESPNOW_RECEIVER

#endif // INCLUDE_DRONE

/******************************************************************/


void externalAlert(const char* subject, const char* message) {
  // alert any configured external servers
#if INCLUDE_TGRAM
  if (tgramUse) tgramAlert(subject, message);
#endif
#if INCLUDE_SMTP
  if (smtpUse) emailAlert(subject, message);
#endif
}

void displayAudioLed(int16_t audioSample) {}

void setupAudioLed() {}

int8_t checkPotVol(int8_t adjVol) {
  return adjVol; // dummy
}

void applyFilters() {
  applyVolume();
}

#if !INCLUDE_PERIPH
float readVoltage() {
  return -1.0f;
}

float readTemperature(bool isCelsius, bool onlyDS18) {
  return readInternalTemp();
}
#endif

void auxProcess(const uint8_t* payload, uint8_t length) {
  // auxiliary processes payload received from client over uart
  int controlVal = 0;
  if (payload[0] == 'F') {
#if INCLUDE_DRONE
    // DS4 or web drone command from camera device
    AppControllerPacket p;
    memcpy(&p, payload, length);
    processControllerCommand(p);
    showControllerCommand(p);
#endif
  } else {
    // payload[0] identifies peripheral to write
    memcpy(&controlVal, payload + 1, sizeof(controlVal));
    setPeripheral((char)payload[0], controlVal, true);
  }
}

void auxResponse(const uint8_t* payload, uint8_t length) {
  // client processes payload returned by auxiliary over uart
}

bool appDataFiles() {
  // callback from setupAssist.cpp, for any app specific files 
  return true;
}

void currentStackUsage() {
  checkStackUse(captureHandle, 0);
#if INCLUDE_SMTP
  checkStackUse(emailHandle, 2);
#endif
#if INCLUDE_FTP
  checkStackUse(fsHandle, 3);
#endif
  checkStackUse(logHandle, 4);
#if INCLUDE_AUDIO
  checkStackUse(audioHandle, 5);
#endif
#if INCLUDE_MQTT
  checkStackUse(mqttTaskHandle, 6);
#endif
  // 7: pingtask
  checkStackUse(playbackHandle, 8);
#if INCLUDE_PERIPH
 #if INCLUDE_DS18B20
  checkStackUse(DS18B20handle, 1);
 #endif
  checkStackUse(servoHandle, 9);
  checkStackUse(stickHandle, 10);
  checkStackUse(heartBeatHandle, 14);
  checkStackUse(battHandle, 15);
#endif
#if INCLUDE_TGRAM
  checkStackUse(telegramHandle, 11);
#endif
#if INCLUDE_TELEM
  checkStackUse(telemetryHandle, 12);
#endif
#if INCLUDE_UART
  checkStackUse(uartRxHandle, 13);
#endif
#ifndef AUXILIARY
  // 16: http webserver
  for (int i=0; i < numStreams; i++) checkStackUse(sustainHandle[i], 17 + i);
#endif
}

static void stopRC() {
  // stop RC movement if connection lost
#if INCLUDE_PERIPH
  setLightsRC(false);
#endif
#if INCLUDE_MCPWM
  if (motorFwdPin > 0) motorSpeed(0, true);
  if (motorFwdPinR > 0) motorSpeed(0, false); 
#endif
}

#define EXT_NOCT_HOST "api.sunrise-sunset.org"
#define EXT_NOCT_PATH "/json?lat=%0.6f&lng=%0.6f&formatted=0"

void getNocturnal() {
#ifndef AUXILIARY
  // Get length of current location night time in secs
  if (doGetExtIP) {  // needed for lat lon
    NetworkClientSecure hclient;
    if (remoteServerConnect(hclient, EXT_NOCT_HOST, HTTPS_PORT, GETEXTNOCT)) {
      HTTPClient http;
      int httpCode = HTTP_CODE_NOT_FOUND;
      char extNoctPath[100];
      sprintf(extNoctPath, EXT_NOCT_PATH, latLon[0], latLon[1]);
      if (http.begin(hclient, EXT_NOCT_HOST, HTTPS_PORT, extNoctPath)) {
        httpCode = http.GET();
        if (httpCode == HTTP_CODE_OK) {
          String payload = http.getString();
          char jsonVal[FILE_NAME_LEN] = "";
          if (getJsonValue(payload.c_str(), "day_length", jsonVal)) {
            deepSleepTimer = DAY_LENGTH - atoi(jsonVal);
            setGetNocturnal = false;
          }
          else LOG_WRN("'day_length' field not present");
        } else LOG_WRN("Noctural duration request failed, error: %s", http.errorToString(httpCode).c_str());
        http.end();
      }
      remoteServerClose(hclient);
    }
  }
  if (deepSleepTimer) LOG_INF("Night time duration: %lu secs at Lat: %0.6f, Lon: %0.6f", deepSleepTimer, latLon[0], latLon[1]);
#endif
}

void doAppPing(bool timeSynced) {
  if (DEBUG_MEM) {
    currentStackUsage();
    checkMemory();
  }
  if (checkAlarm()) {
    remoteServerReset();
#ifndef AUXILIARY
    setExtIP = true; // if case Ext IP changed
#endif
#if INCLUDE_SMTP
    if (smtpUse) {
      emailCount = 0;
      LOG_INF("Reset daily email allowance");
    }
#endif
    LOG_INF("Daily rollover");
  }
#if INCLUDE_EXTHB
  if (external_heartbeat_active) sendExternalHeartbeat();
#endif
  // check for night time actions
#if INCLUDE_PERIPH
  static bool atNight = false;
#endif
#ifndef AUXILIARY
  if (wakeUse && wakePin < 0 && deepSleepTimer == 0 && timeSynced) setGetNocturnal = true;
  if (isNight(nightSwitch)) {
    if (wakeUse) {
      digitalWrite(PWDN_GPIO_NUM, 1); // power down camera
      goToSleep(true);
    }

#if INCLUDE_PERIPH
    if (relayPin && relayMode && !atNight) {
      // turn on relay at night
      digitalWrite(relayPin, HIGH);
      atNight = true; 
    }
  } else if (relayPin && relayMode && atNight) {
    // turn off relay if day
    digitalWrite(relayPin, LOW); 
    atNight = false; 
#endif
  }
#endif // AUXILIARY
}

bool appSetup() {
#ifndef AUXILIARY
  LOG_INF("Selected board %s", CAM_BOARD);
  if (saveFailure[0]) {
    snprintf(startupFailure, SF_LEN, STARTUP_FAIL "%s", saveFailure);
    saveFailure[0] = 0;
    return false;
  }
  if (!prepCam()) return false;
  startSustainTasks(); 
  if (!prepRecording()) return false;
#ifdef ESPNOW_RECEIVER
  if (espNowPrep()) {
    // wait until connection has started or a failure occurs
    LOG_INF("Wait for ESP-NOW connection");
////    setLamp(DevStatus::DISCONNECTED); // tbd
    espNowConnect();
  }
#endif
#else // AUXILIARY
 #if INCLUDE_DRONE
  LOG_INF("Drone flight controller");
  setDronePinout();
 #else
  LOG_INF("AUXILIARY mode without camera");
 #endif
#endif // AUXILIARY
#if INCLUDE_SMTP
  prepSMTP(); 
#endif
#if INCLUDE_FTP_HFS
  prepUpload();
#endif
#if INCLUDE_UART
  prepUart();
#endif
#if INCLUDE_PERIPH
  prepPeripherals();
 #if INCLUDE_MCPWM 
  prepMotors();
 #endif
  stopRC();
#endif
#if INCLUDE_AUDIO
  prepAudio(); 
#endif
#if INCLUDE_TGRAM
  prepTelegram();
#endif
#if INCLUDE_I2C
  prepI2C();
 #if INCLUDE_TELEM
  prepTelemetry();
 #endif
#endif
#if INCLUDE_GPS
  prepGPS();
#endif
#if INCLUDE_RTSP
  prepRTSP();
#endif
#if INCLUDE_DRONE
 #ifndef ESPNOW_RECEIVER
  prepUSB();
 #endif
 #ifdef AUXILIARY
  prepDrone();
 #endif
#endif
  return true;
}

#ifndef AUXILIARY

/************** telegram app specific **************/

void tgramAlert(const char* subject, const char* message) {
  // send motion alert to Telegram
  const char* pos1 = strchr(subject + 1, '/'); // extract filename
  const char* pos2 = strrchr(subject + 1, '.'); // remove extension
  // make filename into command
  if (pos1 != NULL && pos2 != NULL && pos2 > pos1) {
    size_t len = pos2 - pos1;
    snprintf(alertCaption, sizeof(alertCaption), "%.*s from %s", (int)len, pos1, hostName);
    alertReady = true; // return image
  } else LOG_WRN("Unable to send motion alert");
}

static bool downloadAvi(const char* userCmd) {
  const char* pos = strchr(userCmd, '_'); // if contains '_', assume filename
  if (pos != NULL) {
    // add folder name and avi extension to incoming file name
    char fileName[FILE_NAME_LEN];
    int folderLen = pos - userCmd;
    if (userCmd[0] == '/') {
      snprintf(fileName, sizeof(fileName), "%.*s/%s.avi", folderLen, userCmd, userCmd + 1);
    } else {
      snprintf(fileName, sizeof(fileName), "/%.*s/%s.avi", folderLen, userCmd, userCmd);
    }
    if (STORAGE.exists(fileName)) sendTgramFile(fileName, "video/x-msvideo", "");
    else sendTgramMessage("AVI file not found: ", fileName, "");
  }
  return (bool)pos;
}

bool appSpecificSMTP() {
#if INCLUDE_SMTP
  return waitForFrame();
#endif
  return false;
}

void appSpecificTelegramTask(void* p) {
#if INCLUDE_TGRAM
  // process Telegram interactions
  snprintf(tgramHdr, FILE_NAME_LEN - 1, "%s\n Ver: " APP_VER "\n\n/snap\n\n/log\n\n/extIP", hostName); 
  sendTgramMessage("Rebooted", "", "");
  char userCmd[FILE_NAME_LEN];
  
  while (true) {
    // service requests from Telegram
    if (getTgramUpdate(userCmd)) {     
      if (!strcmp(userCmd, "/snap")) {
        sprintf(userCmd, "/snap from %s", hostName);
        if (waitForFrame()) sendTgramPhoto(alertBuffer, alertBufferSize, userCmd);
      } else if (!strcmp(userCmd, "/log")) {
        // build unique ram log file name using time 
        char ramLogName[FILE_NAME_LEN];
        sprintf(ramLogName, "%s/ramlog_", DATA_DIR);
        time_t currEpoch = getEpoch();
        strftime(ramLogName + strlen(ramLogName), FILE_NAME_LEN - strlen(ramLogName), "%H%M%S", localtime(&currEpoch));
        strcat(ramLogName, TEXT_EXT);
        saveRamLog(ramLogName);   
        sprintf(userCmd, "/log from %s", hostName);
        sendTgramFile(ramLogName, "text/plain", userCmd);
        deleteFolderOrFile(ramLogName);
      } else if (!strcmp(userCmd, "/extIP")) {
        char extIpPt[24];
        snprintf(extIpPt, sizeof(extIpPt), "%s%s", extIP, strlen(portFwd) ? portFwd : "");
        sendTgramMessage("Ext IP: ", extIpPt, "");
      } else {
        // initially assume it is an avi file download request
        if (!downloadAvi(userCmd)) sendTgramMessage("Request not recognised: ", userCmd, "");
      }
    } else {
      // send out any outgoing alerts from app
      if (alertReady) {
        alertReady = false;
        LOG_INF("Notify telegram");
        if (waitForFrame()) sendTgramPhoto(alertBuffer, alertBufferSize, alertCaption);
        alertBufferSize = 0;
      } else delay(5000); // avoid thrashing
    }
  }
#endif // INCLUDE_TGRAM
  vTaskDelete(NULL);
}

#endif // AUXILIARY

/************** default app configuration **************/
const char* appConfig = R"~(
ST_SSID~~99~~na
netMode~0~99~S:WiFi:Ethernet:Eth+AP~Network interface selection
fsPort~21~99~~na
fsServer~~99~~na
ftpUser~~99~~na
fsWd~~99~~na
fsUse~~99~~na
smtp_port~465~99~~na
smtp_server~smtp.gmail.com~99~~na
smtp_login~~99~~na
smtp_email~~99~~na
Auth_Name~~99~~na
useHttps~~99~~na
useSecure~~99~~na
useFtps~~99~~na
extIP~~99~~na
restart~~99~~na
sdLog~0~99~~na
xclkMhz~20~98~~na
ae_level~-2~98~~na
aec~1~98~~na
aec2~1~98~~na
aec_value~204~98~~na
agc~1~98~~na
agc_gain~0~98~~na
autoUpload~0~98~~na
deleteAfter~0~98~~na
awb~1~98~~na
awb_gain~1~98~~na
bpc~1~98~~na
brightness~0~98~~na
colorbar~0~98~~na
contrast~0~98~~na
dcw~1~98~~na
enableMotion~1~98~~na
fps~20~98~~na
framesize~10~98~~na
gainceiling~0~98~~na
hmirror~0~98~~na
lampLevel~0~98~~na
lenc~1~98~~na
lswitch~10~98~~na
micGain~0~98~~na
ampVol~0~98~~na
minf~5~98~~na
motionVal~8~98~~na
quality~12~98~~na
raw_gma~1~98~~na
record~1~98~~na
saturation~0~98~~na
sharpness~0~98~~na
denoise~0~98~~na
special_effect~0~98~~na
timeLapseOn~0~98~~na
timezone~GMT0~98~~na
vflip~0~98~~na
wb_mode~0~98~~na
wpc~1~98~~na
ST_ip~~0~T~Static IP address
ST_gw~~0~T~Router IP address
ST_sn~255.255.255.0~0~T~Router subnet
ST_ns1~~0~T~DNS server
ST_ns2~~0~T~Alt DNS server
AP_Pass~~0~T~AP Password
AP_ip~~0~T~AP IP Address if not 192.168.4.1
AP_sn~~0~T~AP subnet
AP_gw~~0~T~AP gateway
allowAP~1~0~C~Allow simultaneous AP 
doGetExtIP~1~0~C~Enable get external IP
wifiTimeoutSecs~30~0~N~WiFi connect timeout (secs)
wifiPower~0~0~C~Wifi Power 15dBm <> 19.5dBm
logType~0~99~N~Output log selection
ntpServer~pool.ntp.org~0~T~NTP Server address
alarmHour~1~2~N~Hour of day for daily actions
refreshVal~5~2~N~Web page refresh rate (secs)
responseTimeoutSecs~10~2~N~Server response timeout (secs)
useUart~0~3~C~Use UART for Auxiliary connection
uartTxdPin~~3~N~UART TX pin
uartRxdPin~~3~N~UART RX pin
tlSecsBetweenFrames~600~1~N~Timelapse interval (secs)
tlDurationMins~720~1~N~Timelapse duration (mins)
tlPlaybackFPS~1~1~N~Timelapse playback FPS
maxFrames~20000~1~N~Max frames in recording
dashCamOn~0~98~~na
moveStartChecks~5~1~N~Checks per second for start motion
moveStopSecs~2~1~N~Non movement to stop recording (secs)
detectMotionFrames~5~1~N~Num changed frames to start motion
detectNightFrames~10~1~N~Min dark frames to indicate night
detectNumBands~10~1~N~Total num of detection bands
detectStartBand~3~1~N~Top band where motion is checked
detectEndBand~8~1~N~Bottom band where motion is checked
detectChangeThreshold~15~1~N~Pixel difference to indicate change
mlUse~0~1~C~Use Machine Learning
mlProbability~0.8~1~N~ML minimum positive probability 0.0 - 1.0
depthColor~0~1~C~Color depth for motion detection: Gray <> RGB
streamVid~0~8~C~Enable NVR Video stream: /sustain?video=1
streamAud~0~8~C~Enable NVR Audio stream: /sustain?audio=1
streamSrt~0~8~C~Enable NVR Subtitle stream: /sustain?srt=1
smtpUse~0~2~C~Enable email sending
smtpMaxEmails~10~2~N~Max daily alerts
sdMinCardFreeSpace~100~2~N~Min free MBytes on SD before action
sdFreeSpaceMode~1~2~S:No Check:Delete oldest:Ftp then delete~Action mode on SD min free
formatIfMountFailed~0~2~C~Format file system on failure
pirUse~0~3~C~Use PIR for detection
accelUse~0~3~C~Use I2C accelerometer for detection
accelDeg~5~3~N~Min accelerometer degrees movement
lampMode~0~3~S:Manual:Auto~How lamp activated
SVactive~0~3~C~Enable servo use
pirPin~~3~N~Pin used for PIR
lampPin~~3~N~Pin used for Lamp
lampType~0~3~S:Signal:WS2812:RGB~LED type
lampActiveHi~0~3~C~Led active pulled Lo or Hi
servoPanPin~~6~N~Pin used for Pan Servo
servoTiltPin~~6~N~Pin used for Tilt Servo
ds18b20Pin~~3~N~Pin used for DS18B20 temperature sensor
AudActive~0~3~C~Show audio configuration
micSckPin~-1~7~N~Microphone I2S SCK pin
micSWsPin~-1~7~N~Microphone I2S WS, PDM CLK pin
micSdPin~-1~7~N~Microphone I2S SD, PDM DAT pin
mampBckIo~-1~7~N~Amplifier I2S BCLK (SCK) pin
mampSwsIo~-1~7~N~Amplifier I2S LRCLK (WS) pin
mampSdIo~-1~7~N~Amplifier I2S DIN pin
servoDelay~0~6~N~Delay between each 1 degree change (ms)
servoMinAngle~0~6~N~Set min angle for servo model
servoMaxAngle~180~6~N~Set max angle for servo model
servoMinPulseWidth~544~6~N~Set min pulse width for servo model (usecs)
servoMaxPulseWidth~2400~6~N~Set max pulse width for servo model (usecs)
servoCenter~90~6~N~Angle at which servo centered
voltDivider~2~3~N~Voltage divider resistor ratio
voltLow~3~3~N~Warning level for low voltage
voltInterval~5~3~N~Voltage check interval (mins)
voltPin~-1~3~N~ADC Pin used for battery voltage
voltUse~0~3~C~Use Voltage check
wakePin~-1~3~N~Pin used to wake app from sleep
wakeLevel~1~3~C~Pin level (0,1) to wake app from sleep
wakeUse~0~3~C~Deep sleep app during night
mqtt_active~0~2~C~Mqtt enabled
mqtt_broker~~2~T~Mqtt server ip to connect
mqtt_port~1883~2~N~Mqtt server port
mqtt_user~~2~T~Mqtt user name
mqtt_user_Pass~~2~T~Mqtt user password
mqtt_topic_prefix~homeassistant/~2~T~Mqtt topic path prefix
external_heartbeat_active~0~2~C~External Heartbeat Server enabled
external_heartbeat_domain~~2~T~Heartbeat receiver domain or IP (eg. www.espsee.com)
external_heartbeat_uri~~2~T~Heartbeat receiver URI (eg. /heartbeat/)
external_heartbeat_port~443~2~N~Heartbeat receiver port
external_heartbeat_token~~2~T~Heartbeat receiver auth token
usePing~1~0~C~Use ping
teleUse~0~3~C~Enable telemetry recording
teleInterval~1~3~N~Telemetry collection interval (secs)
RCactive~0~3~C~Enable remote control
servoSteerPin~~4~N~Pin used for steering servo
motorRevPin~~4~N~Pin used for motor reverse / left track 
motorFwdPin~~4~N~Pin used for motor forward / left track 
motorRevPinR~~4~N~Pin used for right track reverse
motorFwdPinR~~4~N~Pin used for right track forward
lightsRCpin~~4~N~Pin used for RC lights output
heartbeatRC~5~4~N~RC connection heartbeat time (secs)
AuxIP~~3~T~Send RC / Servo / PG commands to Auxiliary IP
stickXpin~~4~N~Pin used for joystick steering
stickYpin~~4~N~Pin used for joystick motor
stickzPushPin~~4~N~Pin used for joystick lights
stickUse~0~4~C~Use joystick
pwmFreq~50~4~N~RC Motor PWM frequency
maxSteerAngle~45~4~N~Max steering angle from straightahead
maxTurnSpeed~50~4~N~Max tracked turn speed differential 
maxDutyCycle~100~4~N~Max motor duty cycle % (speed)
minDutyCycle~10~4~N~Min motor duty cycle % (stop)
allowReverse~1~4~C~Reverse motion required
autoControl~1~4~C~Stop motor or center steering if control inactive
waitTime~20~4~N~Min wait (ms) between RC updates to app
tgramUse~0~2~C~Use Telegram Bot
tgramToken~~2~T~Telegram Bot token
tgramChatId~~2~T~Telegram chat identifier
devHub~0~2~C~Show Camera Hub tab
buzzerUse~0~3~C~Use active buzzer
buzzerPin~~3~N~Pin used for active buzzer
buzzerDuration~~3~N~Duration of buzzer sound in secs
stepIN1pin~-1~5~N~Stepper IN1 pin number
stepIN2pin~-1~5~N~Stepper IN2 pin number
stepIN3pin~-1~5~N~Stepper IN3 pin number
stepIN4pin~-1~5~N~Stepper IN4 pin number
PGactive~0~3~C~Enable photogrammetry
numberOfPhotos~20~5~N~Number of photos
RPM~1~5~N~Turntable revolution speed as RPM
gearing~5.7~5~N~Turntable / motor gearing ratio
clockwise~1~5~C~Clockwise turntable if true
timeForFocus~0~5~N~Time allocated to auto focus (secs)
timeForPhoto~2~5~N~Time allocated to take photo (secs)
pinShutter~-1~5~N~Pin connected to camera shutter
pinFocus~-1~5~N~Pin connected to camera focus
extCam~0~5~C~Use external camera
AtakePhotos~Start~5~A~Start photogrammetry
BabortPhotos~Abort~5~A~Abort photogrammetry
relayPin~-1~3~N~Pin to switch relay 
relayMode~0~3~S:Manual:Night~How relay activated
relaySwitch~0~3~C~Switch relay off / on
I2C0sda~-1~3~N~I2C0 SDA pin if unshared
I2C0scl~-1~3~N~I2C0 SCL pin if unshared
I2C1sda~-1~3~N~I2C1 SDA pin
I2C1scl~-1~3~N~I2C1 SCL pin
RTSP_Name~~8~T~RTSP Auth Username
RTSP_Pass~~8~T~RTSP Auth Password
rtsp00Video~0~8~C~Enable RTSP Video
rtsp01Audio~0~8~C~Enable RTSP Audio
rtsp02Subtitles~0~8~C~Enable RTSP Subtitles
rtsp03Port~554~8~N~RTSP ServerPort
rtsp04VideoPort~5430~8~N~RTSP Video Port
rtsp05AudioPort~5432~8~N~RTSP Audio Port
rtsp06SubtitlesPort~5434~8~N~RTSP Subtitles Port
rtsp07Ip~239.255.0.1~8~T~RTSP Multicast IP
rtsp08MaxC~3~8~N~RTSP Multicast Max Connections
rtsp09TTL~1~8~N~RTSP Multicast Time-to-Live
ethCS~-1~9~N~Ethernet CS pin
ethInt~-1~9~N~Ethernet Interrupt pin
ethRst~-1~9~N~Ethernet Reset pin
ethSclk~-1~9~N~Ethernet SPI clock pin
ethMiso~-1~9~N~Ethernet SPI MISO pin
ethMosi~-1~9~N~Ethernet SPI MOSI pin
gnssRxdPin~-1~3~N~UART RX - GNSS
gnssTxdPin~-1~3~N~UART TX - GNSS
)~";

