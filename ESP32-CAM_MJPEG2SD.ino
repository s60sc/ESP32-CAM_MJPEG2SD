/*
* Capture ESP32 Cam JPEG images into a AVI file and store on SD
* AVI files stored on the SD card can also be selected and streamed to a browser as MJPEG.
*
* s60sc 2020 - 2026
*/

#include "ESP32-CAM_MJPEG2SD.h"

void setup() {

  vTaskDelay(pdMS_TO_TICKS(1000)); // pre-start delay to partially address the cold-start problem
  bool res = utilsStartup();
#ifndef AUXILIARY
  if (res) {
    vTaskDelay(pdMS_TO_TICKS(200)); // allow SD card and system to settle before camera initialization
    initCam();
    vTaskDelay(pdMS_TO_TICKS(200)); // allow camera sensor internal regulators and clocks to stabilize
  }
#endif
  // connect network (WiFi or Ethernet per config) and start web server
  if (startNetwork()) {
    if (res) {
      // start rest of services
      appSetup(); 
      checkMemory();
    }
  }
  checkAppReady();
}

void loop() {
  // confirm not blocked in setup
  LOG_INF("=============== Total tasks: %u ===============\n", uxTaskGetNumberOfTasks() - 1);
  vTaskDelay(pdMS_TO_TICKS(1000));
  vTaskDelete(NULL); // free 8k ram
}
