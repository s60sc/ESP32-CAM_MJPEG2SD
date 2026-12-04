// Provides web server for user control of app
// 
// s60sc 2022 - 2026

#include "appGlobals.h"

#define MAX_HANDLERS 12

char inFileName[IN_FILE_NAME_LEN];
// room for key + a percent-encoded value (each ':' '/' becomes 3 chars); 96 bytes
// rejected values such as long URLs with "400 Invalid query string"
#define QUERY_LEN (FILE_NAME_LEN + 3 * IN_FILE_NAME_LEN)
static char variable[QUERY_LEN];
static char value[IN_FILE_NAME_LEN];
static char retainAction[2];
int refreshVal = 5000; // msecs

static httpd_handle_t httpServer = NULL; // web server port
static int fdWs = -1; // websocket sockfd
static httpd_handle_t sseSocketHD = NULL; // SSE support
static int sseSocketFD = -1;
static SemaphoreHandle_t sseMutex = NULL;
bool useHttps = false;
bool useSecure = false;
bool heartBeatDone = false;

static byte* chunk;

// Authorization cache static variables
static char expectedAuthCache[128] = {0};
static bool authCacheValid = false;

esp_err_t sendChunks(File df, httpd_req_t *req, bool endChunking) {   
  // use chunked encoding to send large content to browser
  size_t chunksize = 0;
  esp_err_t res = ESP_OK;
  const size_t sendBlockSize = 1440; // Aligned with default value of TCP_MSS (1440) - maximum safe capacity in the official arduino-esp32 core, for optimal lwIP flow control
  while ((chunksize = df.read(chunk, sendBlockSize))) {
  	res = httpd_resp_send_chunk(req, (char*)chunk, chunksize);
    if (res != ESP_OK) break;
    // httpd_sess_update_lru_counter(req->handle, httpd_req_to_sockfd(req));
  } 
  if (endChunking) {
    df.close();
    if (res == ESP_OK) httpd_resp_sendstr_chunk(req, NULL);
  }
  if (res != ESP_OK) LOG_WRN("Failed to send to browser: %s, err %s", inFileName, espErrMsg(res));
  return res;
}

static void sendEscaped(httpd_req_t* req, const char* s) {
  // HTML-escape text into a chunked response
  char buf[64];
  size_t n = 0;
  for (; *s; s++) {
    const char* rep = NULL;
    switch (*s) {
      case '<': rep = "&lt;"; break;
      case '>': rep = "&gt;"; break;
      case '&': rep = "&amp;"; break;
      case '"': rep = "&quot;"; break;
      case '\'': rep = "&#39;"; break;
    }
    size_t rl = rep ? strlen(rep) : 1;
    if (n + rl >= sizeof(buf)) { httpd_resp_send_chunk(req, buf, n); n = 0; }
    if (rep) { memcpy(buf + n, rep, rl); n += rl; }
    else buf[n++] = *s;
  }
  if (n) httpd_resp_send_chunk(req, buf, n);
}

esp_err_t fileHandler(httpd_req_t* req, bool download) {
  // send file contents to browser
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  if (!strcmp(inFileName, LOG_FILE_PATH)) flush_log(false);
  File df = STORAGE.open(inFileName);
  if (!df) {
    LOG_WRN("File does not exist or cannot be opened: %s", inFileName);
    httpd_resp_send_404(req);
    return ESP_FAIL;
  } 
  if (!df.size()) {
    // file is empty
    df.close();
    httpd_resp_sendstr(req, NULL);
    return ESP_OK;
  }
  
  // Check if browser already has this version of the file
  static char etag[32]; // httpd keeps a pointer to header values until the response is sent
  snprintf(etag, sizeof(etag), "\"%x-%lx\"", (unsigned)df.size(), (unsigned long)df.getLastWrite());
  char inVer[32];
  if (httpd_req_get_hdr_value_str(req, "If-None-Match", inVer, sizeof(inVer)) == ESP_OK && !strcmp(inVer, etag)) {
    // already has version cached, no need to resend
    df.close();
    httpd_resp_set_status(req, "304 Not Modified");
    return httpd_resp_send(req, NULL, 0);
  }
  // this version not cached, so send it
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(req, "ETag", etag);
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  return (download) ? downloadFile(df, req) : sendChunks(df, req);
}

static void displayLog(httpd_req_t *req) {
  // output ram log to browser
  if (logType == 0) {
    int startPtr = getLogStartPtr(mlogEnd);
    int endPtr = mlogEnd;   
    httpd_resp_set_type(req, "text/plain"); 
    
    // output log in chunks
    do {
      int maxChunk = startPtr < endPtr ? endPtr - startPtr : RAM_LOG_LEN - startPtr;
      size_t chunkSize = std::min(CHUNKSIZE, maxChunk);    
      if (chunkSize > 0) httpd_resp_send_chunk(req, messageLog + startPtr, chunkSize); 
      startPtr += chunkSize;
      if (startPtr >= RAM_LOG_LEN) startPtr = 0;
    } while (startPtr != endPtr);
    httpd_resp_sendstr_chunk(req, NULL);
  } 
}

void updateAuthCache() {
  // Pre-compute and cache the expected Authorization header value
  if (Auth_Name[0] && Auth_Pass[0]) {
    size_t credLen = strlen(Auth_Name) + strlen(Auth_Pass) + 2; // +2 for colon & terminator
    char credentials[credLen];
    snprintf(credentials, credLen, "%s:%s", Auth_Name, Auth_Pass);
    const char* encodedCreds = encode64(credentials);
    size_t expectedLen = (sizeof("Basic ") - 1) + strlen(encodedCreds) + 1;
    
    if (expectedLen < sizeof(expectedAuthCache)) {
      snprintf(expectedAuthCache, sizeof(expectedAuthCache), "Basic %s", encodedCreds);
      authCacheValid = true;
    } else {
      authCacheValid = false; // Credentials too long for the fixed cache
    }
  } else {
    expectedAuthCache[0] = '\0';
    authCacheValid = false;
  }
}

bool checkAuth(httpd_req_t* req) {
#if USE_EMBEDDED
  if (!appSpecificRequestCheck(req)) return false; // CSRF / DNS rebinding guard
#endif
  // check if authentication is required
  if (Auth_Name[0] && Auth_Pass[0]) {
    // Lazy initialization of the cached credentials if not already valid
    if (!authCacheValid) {
      updateAuthCache();
    }

    // Fallback deny if cache couldn't be built (e.g., credentials exceeded cache size)
    if (!authCacheValid) {
      httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic");
      httpd_resp_set_status(req, "401 Unauthorised");
      httpd_resp_sendstr(req, NULL);
      return false;
    }

    size_t authHdrLen = httpd_req_get_hdr_value_len(req, "Authorization");
    bool authenticated = false;

    if (authHdrLen) {
      // check credentials supplied are valid
      size_t authLen = authHdrLen + 1;
      char auth[authLen];
      if (httpd_req_get_hdr_value_str(req, "Authorization", auth, authLen) == ESP_OK) {
        if (strcmp(auth, expectedAuthCache) == 0) {
          authenticated = true;
        }
      }
    }
    
    if (!authenticated) {
      // not authenticated
      httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic");
      httpd_resp_set_status(req, "401 Unauthorised");
      httpd_resp_sendstr(req, NULL);
      return false;
    }
  }
  return true; // authentication ok or not required
}

bool isPathTraversal(const char* path) {
  if (!path) return false;
  return strstr(path, "../") || strstr(path, "..\\") ||
         strstr(path, "/..") || strstr(path, "\\..") ||
         !strcmp(path, "..");
}

static esp_err_t indexHandler(httpd_req_t* req) {
  strcpy(inFileName, INDEX_PAGE_PATH);
  if (isPathTraversal(inFileName)) {
    LOG_WRN("Path traversal attempt detected in index: %s", inFileName);
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }  // first check if a startup failure needs to be reported
  if (startupFailure[0]) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr_chunk(req, failPageS_html);
    sendEscaped(req, startupFailure); // contains user supplied URLs
    httpd_resp_sendstr_chunk(req, failPageE_html);
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
  }
  // Show wifi wizard if not setup, using access point mode
  if (!STORAGE.exists(INDEX_PAGE_PATH) && !netIsConnected()) {
    // Open a basic wifi setup page
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, setupPage_html);
  } else if (!checkAuth(req)) return ESP_OK; // check if authentication required & passed
#if USE_EMBEDDED
  if (appSpecificPageHandler(req, INDEX_PAGE_PATH) == ESP_OK) return ESP_OK; // built-in page
#endif
  return fileHandler(req);
}

esp_err_t extractHeaderVal(httpd_req_t *req, const char* variable, char* value, size_t valueSize) {
  // check if header field present, if so extract value
  esp_err_t res = ESP_FAIL;
  size_t hdrFieldLen = httpd_req_get_hdr_value_len(req, variable);
  if (!hdrFieldLen) return ESP_ERR_INVALID_ARG; // header not present
  else if (hdrFieldLen >= valueSize - 1) LOG_WRN("Field %s value too long (%d)", variable, hdrFieldLen);
  else {
    res = httpd_req_get_hdr_value_str(req, variable, value, hdrFieldLen + 1);
    if (res != ESP_OK) LOG_ERR("Value for %s could not be retrieved: %s", variable, espErrMsg(res));
  }
  return res;
}

esp_err_t extractQueryKeyVal(httpd_req_t *req, char* variable, char* value, size_t valueSize) {
  // get variable and value pair from URL query
  size_t queryLen = httpd_req_get_url_query_len(req) + 1;
  if (queryLen > QUERY_LEN) {
    LOG_ERR("Query string too long");
    httpd_resp_set_status(req, "400 Invalid query string");
    httpd_resp_sendstr(req, NULL);
    return ESP_FAIL;
  }
  httpd_req_get_url_query_str(req, variable, queryLen);
  // extract key
  char* endPtr = strchr(variable, '=');
  if (endPtr != NULL) {
    *endPtr = 0; // split variable into 2 strings, first is key name
    urlDecode(endPtr + 1); // decode before copying, the encoded form is up to 3x longer
    if (strlen(endPtr + 1) >= valueSize) {
      LOG_WRN("Value for %s too long", variable);
      httpd_resp_set_status(req, "400 Value too long");
      httpd_resp_sendstr(req, NULL);
      return ESP_FAIL;
    }
    strlcpy(value, endPtr + 1, valueSize);
    urlDecode(variable);
    if (strlen(variable) >= FILE_NAME_LEN) variable[FILE_NAME_LEN - 1] = 0; // keys go to FILE_NAME_LEN buffers
    if (isPathTraversal(variable) || isPathTraversal(value)) {
      LOG_WRN("Path traversal attempt detected in query string");
      httpd_resp_set_status(req, "400 Bad Request");
      httpd_resp_sendstr(req, "Path traversal not allowed");
      return ESP_FAIL;
    }  
  } else {
  	urlDecode(variable);
    LOG_ERR("Invalid query string %s", variable);
    httpd_resp_set_status(req, "400 Invalid query string");
    httpd_resp_sendstr(req, NULL);
    return ESP_FAIL;
  }
  return ESP_OK;
}

// MIME lookup table and helper function
struct MimeEntry {
    const char* ext;
    const char* mime;
};

static const MimeEntry mimeTable[] = {
    {".html", "text/html"},
    {".htm",  "text/html"},
    {".js",   "text/javascript"},
    {".css",  "text/css"},
    {".txt",  "text/plain"},
    {".ico",  "image/x-icon"},
    {".svg",  "image/svg+xml"},
    {NULL,    NULL} // Sentinel
};

static const char* getMimeType(const char* filename) {
    if (!filename) return "application/octet-stream";
    const char* dot = strrchr(filename, '.');
    if (dot) {
        for (size_t i = 0; mimeTable[i].ext != NULL; i++) {
            // Case-insensitive comparison for file extensions
            if (strcasecmp(dot, mimeTable[i].ext) == 0) {
                return mimeTable[i].mime;
            }
        }
    }
    return "application/octet-stream"; // Default fallback for unknown types
}

static esp_err_t webHandler(httpd_req_t* req) {
    if (!checkAuth(req)) return ESP_OK;
    
    // Return required web page or component to browser using filename from query string
    size_t queryLen = httpd_req_get_url_query_len(req) + 1;
    if (queryLen > FILE_NAME_LEN) { // file names: keep the original limit
        LOG_ERR("Query string too long");
        httpd_resp_set_status(req, "400 Invalid query string");
        httpd_resp_sendstr(req, NULL);
        return ESP_FAIL;
    }
    
    httpd_req_get_url_query_str(req, variable, queryLen);
    urlDecode(variable);

    // Strip query parameters for cache busting (e.g., common.js?v=41)
    char* qmark = strchr(variable, '?');
    if (qmark != NULL) *qmark = '\0';
    char* ampersand = strchr(variable, '&');
    if (ampersand != NULL) *ampersand = '\0';

#if USE_EMBEDDED
    if (!strcmp(variable, "OTA.htm")) {
      httpd_resp_send_404(req); // use OTA in webPages.h
      return ESP_OK;
    } else if (appSpecificPageHandler(req, variable) == ESP_OK) return ESP_OK; // return webPages.h
#endif

    // Special case for hardcoded OTA page, if index html is defective
    if (!strcmp(variable, "OTA.htm")) {
        httpd_resp_set_type(req, "text/html");
        return httpd_resp_sendstr(req, otaPage_html);
    }

    // Construct full path first
    int dlen = snprintf(inFileName, sizeof(inFileName), "%s/%s", DATA_DIR, variable);               
    if (dlen < 0 || dlen >= sizeof(inFileName)) {
        LOG_WRN("File name truncated or snprintf error");
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    // Single robust path traversal check AFTER path construction
    if (isPathTraversal(inFileName)) {
        LOG_WRN("Path traversal attempt detected in formatted path: %s", inFileName);
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    // Set MIME type using optimized lookup table
    httpd_resp_set_type(req, getMimeType(variable));

    return fileHandler(req);
}

static esp_err_t controlHandler(httpd_req_t *req) {
  // process control query from browser 
  // obtain details from query string
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  if (!checkAuth(req)) return ESP_OK;
  if (extractQueryKeyVal(req, variable, value, sizeof(value)) != ESP_OK) return ESP_FAIL;
  // replies are plain text (default text/html would render reflected user input)
  httpd_resp_set_type(req, "text/plain");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  if (!strcmp(variable, "displayLog")) {
    displayLog(req);
    return ESP_OK;
  }    
  if (!strcmp(variable, "reset")) {
    httpd_resp_sendstr(req, NULL); // stop browser resending reset
    doRestart(value); 
    return ESP_OK;
  }
  if (!strcmp(variable, "startOTA")) {
    if (strstr(value, "..") != NULL || strchr(value, '/') != NULL || strchr(value, '\\') != NULL) {
      LOG_WRN("Path traversal attempt in startOTA: %s", value);
      httpd_resp_send_404(req);
      return ESP_FAIL;
    }
    snprintf(inFileName, IN_FILE_NAME_LEN - 1, "%s/%s", DATA_DIR, value);
    httpd_resp_sendstr(req, NULL);
    return ESP_OK;
  }
  // if not handled by appSpecificWebHandler(), try updateStatus()
  if (appSpecificWebHandler(req, variable, value) == ESP_FAIL) {
    updateStatus(variable, value);
    httpd_resp_sendstr(req, NULL);
  }  
  return ESP_OK;
}

static esp_err_t statusHandler(httpd_req_t *req) {
  if (!checkAuth(req)) return ESP_OK;
  uint8_t filter = (uint8_t)httpd_req_get_url_query_len(req); // filter number is length of query string
  buildJsonString(filter);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_sendstr(req, jsonBuff);
  return ESP_OK;
}

// bounded parser for flat {"key":"value",...} objects
static const char* jsonToken(const char* p, const char* end, char* out, size_t cap) {
  size_t n = 0;
  while (p < end && isspace((unsigned char)*p)) p++;
  if (p >= end) return NULL;
  if (*p == '"') {
    for (p++; p < end && *p != '"'; ) {
      char c = *p++;
      if (c == '\\' && p < end) {
        c = *p++;
        if (c == 'n') c = '\n';
        else if (c == 't') c = '\t';
        else if (c == 'u') {
          unsigned v = 0;
          for (int i = 0; i < 4 && p < end; i++, p++) v = v * 16 + (isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10) & 0xF);
          c = v < 0x80 ? (char)v : '?';
        }
      }
      if (n + 1 < cap) out[n++] = c;
    }
    if (p >= end) return NULL;
    p++; // closing quote
  } else {
    for (; p < end && *p != ',' && *p != '}' && *p != ':'; p++)
      if (n + 1 < cap && !isspace((unsigned char)*p)) out[n++] = *p;
  }
  out[n] = 0;
  return p;
}

bool parseJson(int rxSize) {
  // process json in jsonBuff to extract properly formatted flat key:value pairs
  bool retAction = false;
  if (rxSize < 2 || rxSize >= JSON_BUFF_LEN) {
    LOG_WRN("Received json size invalid %d", rxSize);
    return false;
  }
  jsonBuff[rxSize] = 0; // terminator
  const char* p = jsonBuff;
  const char* end = jsonBuff + rxSize;
  while (p < end && *p != '{') p++;
  if (p++ >= end) return false;
  while (p && p < end) {
    while (p < end && (isspace((unsigned char)*p) || *p == ',')) p++;
    if (p >= end || *p == '}') break;
    p = jsonToken(p, end, variable, FILE_NAME_LEN);
    while (p && p < end && isspace((unsigned char)*p)) p++;
    if (!p || p >= end || *p != ':') break;
    p = jsonToken(p + 1, end, value, sizeof(value));
    if (!p) break;
    if (!strcmp(variable, "action")) {
      strlcpy(retainAction, value, sizeof(retainAction));
      retAction = true;
    } else updateStatus(variable, value);
  }
  return retAction;
}

static esp_err_t sseHandler(httpd_req_t *req) {
  if (!checkAuth(req)) return ESP_OK;
  if (sseMutex == NULL) sseMutex = xSemaphoreCreateMutex();
  // enable Server Sent Events
  const char sseHeader[] = "HTTP/1.1 200 OK\r\n"
                          "Cache-Control: no-store\r\n"
                          "Connection: keep-alive\r\n"
                          "Access-Control-Allow-Origin: *\r\n"
                          "Content-Type: text/event-stream\r\n\r\n"
                          "retry: 5000\r\n\r\n";
  if (sseMutex && xSemaphoreTake(sseMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
    sseSocketHD = req->handle;
    sseSocketFD = httpd_req_to_sockfd(req);
    int res = httpd_socket_send(sseSocketHD, sseSocketFD, sseHeader, strlen(sseHeader), 0);
    if (res < 0) {
      sseSocketFD = -1;
      sseSocketHD = NULL;
    }
    xSemaphoreGive(sseMutex);
  }
  return ESP_OK;
}

static void onClose(httpd_handle_t hd, int fd) {
  if (sseMutex && xSemaphoreTake(sseMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    if (fd == sseSocketFD) {
      sseSocketFD = -1;
      sseSocketHD = NULL;
    }
    xSemaphoreGive(sseMutex);
  } else if (fd == sseSocketFD) {
    sseSocketFD = -1;
    sseSocketHD = NULL;
  }
  close(fd);
}

#define SSESEP "\r\n\r\n" // SSE event separator
void sendSSE(const char* eventType, const char* eventData) {
  // send event data to browser (serialized across FreeRTOS tasks)
  if (sseSocketFD <= 0 || sseSocketHD == NULL || sseMutex == NULL) return;
  if (xSemaphoreTake(sseMutex, pdMS_TO_TICKS(100)) != pdTRUE) return;
  if (sseSocketFD > 0 && sseSocketHD != NULL) {
    char eventMsg[32];
    int msgLen = snprintf(eventMsg, sizeof(eventMsg), "event: %s\ndata: ", eventType);
    if (msgLen >= (int)sizeof(eventMsg)) msgLen = sizeof(eventMsg) - 1;
    int res = httpd_socket_send(sseSocketHD, sseSocketFD, eventMsg, msgLen, 0);
    if (res >= 0) res = httpd_socket_send(sseSocketHD, sseSocketFD, eventData, strlen(eventData), 0);
    if (res >= 0) res = httpd_socket_send(sseSocketHD, sseSocketFD, SSESEP, (sizeof(SSESEP) - 1), 0);
    if (res == HTTPD_SOCK_ERR_TIMEOUT) esp_rom_printf("SENDSSE: Timeout/interrupted while using socket\n");
    else if (res == HTTPD_SOCK_ERR_FAIL) {
      esp_rom_printf("SENDSSE: Unrecoverable error while using socket\n");
      sseSocketFD = -1;
      sseSocketHD = NULL;
    }
    else if (res == HTTPD_SOCK_ERR_INVALID) {
      esp_rom_printf("SENDSSE: Invalid arguments %s, %s\n", eventType, eventData);
      sseSocketFD = -1;
      sseSocketHD = NULL;
    }
  }
  xSemaphoreGive(sseMutex);
}

static esp_err_t updateHandler(httpd_req_t *req) {
  if (!checkAuth(req)) return ESP_OK;
  // bulk update of config, extract key pairs from received json string
  // receive the whole body at increasing offsets (was overwritten per chunk)
  size_t total = req->content_len;
  if (!total || total >= JSON_BUFF_LEN) {
    httpd_resp_set_status(req, "413 Payload Too Large");
    httpd_resp_sendstr(req, NULL);
    return ESP_OK;
  }
  size_t got = 0;
  int timeouts = 0;
  while (got < total) {
    int ret = httpd_req_recv(req, jsonBuff + got, total - got);
    if (ret == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
    if (ret <= 0) {
      LOG_WRN("Update request failed with status %i", ret);
      break;
    }
    got += ret;
  }
  httpd_resp_sendstr(req, NULL);
  if (got == total && parseJson((int)got)) appSpecificWebHandler(req, "action", retainAction);
  return got == total ? ESP_OK : ESP_FAIL;
}

void progress(size_t prg, size_t sz) {
  static uint8_t pcProgress = 0;
  if (calcProgress(prg, sz, 5, pcProgress)) LOG_INF("OTA uploaded %d%%", pcProgress); 
}

esp_err_t uploadHandler(httpd_req_t *req) {
  if (!checkAuth(req)) return ESP_OK;
  // upload file for storage or firmware update
  esp_err_t res = ESP_OK;
  size_t fileSize = req->content_len;
  size_t rxSize = min(fileSize, (size_t)JSON_BUFF_LEN);
  int bytesRead = -1;
  LOG_INF("Upload file %s", inFileName);
  
  if (isPathTraversal(inFileName)) {
    LOG_WRN("Path traversal attempt detected in upload: %s", inFileName);
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }
  
  if (strstr(inFileName, ".bin") != NULL) {
    // partition update - sketch or SPIFFS
    LOG_INF("Firmware update using file %s", inFileName);
    OTAprereq();
    if (fdWs >= 0) httpd_sess_trigger_close(httpServer, fdWs);
    // a spiffs binary must have 'spiffs' in the filename
    int cmd = (strstr(inFileName, "spiffs") != NULL) ? U_SPIFFS : U_FLASH;
    if (cmd == U_SPIFFS) STORAGE.end(); // close relevant file system
    bool otaOk = false;
    if (Update.begin(UPDATE_SIZE_UNKNOWN, cmd)) {
      do {
        bytesRead = httpd_req_recv(req, jsonBuff, rxSize);
        if (bytesRead < 0) {  
          if (bytesRead == HTTPD_SOCK_ERR_TIMEOUT) {
            delay(10);
            continue;
          } else {
            LOG_WRN("Upload request failed with status %i", bytesRead);
            break;
          }
        }
        Update.write((uint8_t*)jsonBuff, (size_t)bytesRead);
        Update.onProgress(progress);
        fileSize -= bytesRead;
      } while (bytesRead > 0);
      if (!fileSize) otaOk = Update.end(true); // true to set the size to the current progress
    }
    if (!otaOk) {
      if (!Update.hasError()) Update.abort();
      LOG_WRN("OTA failed: %s", Update.hasError() ? Update.errorString() : "upload incomplete");
    } else LOG_INF("OTA update complete for %s", cmd == U_FLASH ? "Sketch" : "SPIFFS");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, otaOk ? "OTA update complete, restarting ..." : "OTA update failed, restarting ...");   
    doRestart("Restart after OTA");

  } else {
    // create / replace data file on storage
    File uf = STORAGE.open(inFileName, FILE_WRITE);
    if (!uf) LOG_WRN("Failed to open %s on storage", inFileName);
    else {
      // obtain file content
      do {
        bytesRead = httpd_req_recv(req, jsonBuff, rxSize);
        if (bytesRead < 0) {  
          if (bytesRead == HTTPD_SOCK_ERR_TIMEOUT) {
            delay(10);
            continue;
          } else {
            LOG_WRN("Upload request failed with status %i", bytesRead);
            break;
          }
        }
        uf.write((const uint8_t*)jsonBuff, bytesRead);
      } while (bytesRead > 0);
      uf.close();
      res = bytesRead < 0 ? ESP_FAIL : ESP_OK;
      httpd_resp_sendstr(req, res == ESP_OK ? "Completed upload file" : "Failed to upload file, retry");
      if (res == ESP_OK) LOG_INF("Uploaded file %s", inFileName);
      else LOG_WRN("Failed to upload file %s", inFileName);     
    }
  }
  return res;
}

static esp_err_t setupHandler(httpd_req_t *req) {
  if (!checkAuth(req)) return ESP_OK;
  // Scan for WiFi networks
  // bounded, SSIDs escaped, at most 20 networks, valid JSON also with none found
  int w = (netMode == 0) ? WiFi.scanNetworks() : 0;
  // Start building the JSON string
  char* p = jsonBuff;
  char* end = jsonBuff + JSON_BUFF_LEN - 4;
  p += snprintf(p, end - p, "{\"networks\":[");
  for (int i = 0; i < w && i < 20 && p < end - 160; ++i) {
    p += snprintf(p, end - p, "%s{\"ssid\":\"", i ? "," : "");
    String ssid = WiFi.SSID(i); // keep the String alive while reading its buffer
    for (const char* c = ssid.c_str(); *c && p < end - 100; c++) {
      if (*c == '"' || *c == '\\') *p++ = '\\';
      *p++ = ((unsigned char)*c < 0x20) ? '?' : *c;
    }
    p += snprintf(p, end - p, "\",\"encryption\":\"%s\",\"strength\":\"%ld\"}", getEncType(i), (long)WiFi.RSSI(i));
  }
  snprintf(p, jsonBuff + JSON_BUFF_LEN - p, "]}");
  if (w > 0) WiFi.scanDelete();
  // Set the response type to JSON and send JSON
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
  httpd_resp_sendstr(req, jsonBuff);
  return ESP_OK;
}


static esp_err_t sendCrossOriginHeader(httpd_req_t *req) {
  // prevent CORS from blocking request
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Access-Control-Max-Age", "600");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "POST,GET,HEAD,OPTIONS");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "*");
  httpd_resp_set_status(req, "204");
  httpd_resp_sendstr(req, NULL); 
  return ESP_OK;
}

static bool checkWsSocketStatus() {
  // Check if connection is active and is a WebSocket
  return (httpd_ws_get_fd_info(httpServer, fdWs) == HTTPD_WS_CLIENT_WEBSOCKET) ? true : false;
}

bool wsAsyncSendText(const char* wsData) {
  // websockets send text function, used for async logging and status updates
  if (checkWsSocketStatus()) {
    // send if connection active
    httpd_ws_frame_t wsPkt;
    memset(&wsPkt, 0, sizeof(httpd_ws_frame_t));
    wsPkt.payload = (uint8_t*)wsData;
    wsPkt.len = strlen(wsData);
    wsPkt.type = HTTPD_WS_TYPE_TEXT;
    wsPkt.final = true;
    esp_err_t ret = httpd_ws_send_frame_async(httpServer, fdWs, &wsPkt);
    ////if (ret != ESP_OK) LOG_WRN("websocket send failed with %s", esp_err_to_name(ret));
    return ret == ESP_OK ? true : false;
  } 
  return false;
}

bool wsAsyncSendJson(const char* dataType, const char* wsData) {
  // build json to send
  char wsJson[strlen(dataType) + strlen(wsData) + 30];
  sprintf(wsJson, "{\"type\":\"%s\",\"payload\":{%s}}", dataType, wsData);
  return wsAsyncSendText(wsJson);
}

void wsAsyncSendBinary(uint8_t* data, size_t len) {
  // websockets send binary function, used for app specific features
  if (checkWsSocketStatus()) {
    if (data == NULL || len == 0) {
      LOG_WRN("Invalid data or length: data=%p, len=%u", data, len);
      return;
    }
    // send if connection active
    httpd_ws_frame_t wsPkt;
    memset(&wsPkt, 0, sizeof(httpd_ws_frame_t)); // Initialize all fields to zero
    wsPkt.type = HTTPD_WS_TYPE_BINARY;
    wsPkt.payload = data;
    wsPkt.len = len;
    esp_err_t ret = httpd_ws_send_frame_async(httpServer, fdWs, &wsPkt);
    if (ret != ESP_OK) LOG_WRN("websocket send failed with %s", esp_err_to_name(ret));
  } // else ignore
}

static esp_err_t wsHandler(httpd_req_t *req) {
  // receive websocket data and determine response
  // if a new connection is received, the old connection is closed, but the browser
  // page on the newer connection may need to be manually refreshed to take over the log
  esp_err_t ret = ESP_OK;
  if (req->method == HTTP_GET) {
    if (!checkAuth(req)) return ESP_OK;
    // websocket connection request from browser client
    if (fdWs != -1) {
      if (fdWs != httpd_req_to_sockfd(req)) {
        // websocket connection from browser when another browser connection is active
        LOG_VRB("closing connection, as newer Websocket on %u", httpd_req_to_sockfd(req));
        // kill older connection
        killSocket();
      }
    }
    fdWs = httpd_req_to_sockfd(req);
    if (fdWs < 0) {
      LOG_WRN("failed to get socket number");
      ret = ESP_FAIL;
    } else LOG_VRB("Websocket connection: %d", fdWs);
  } else {
    // data content received
    httpd_ws_frame_t wsPkt;
    uint8_t wsMsg[MAX_PAYLOAD_LEN];
    memset(&wsPkt, 0, sizeof(httpd_ws_frame_t));
    wsPkt.payload = wsMsg;
    ret = httpd_ws_recv_frame(req, &wsPkt, MAX_PAYLOAD_LEN); 
    if (ret == ESP_OK) {
      if (wsPkt.len >= MAX_PAYLOAD_LEN) {
        LOG_ERR("websocket payload too long %d", wsPkt.len);
        return ESP_FAIL;
      }
      wsMsg[wsPkt.len] = 0; // terminator
      if (wsPkt.type == HTTPD_WS_TYPE_BINARY && wsPkt.len) appSpecificWsBinHandler(wsMsg, wsPkt.len);
      else if (wsPkt.type == HTTPD_WS_TYPE_TEXT) appSpecificWsHandler((const char*)wsMsg);
      else if (wsPkt.type == HTTPD_WS_TYPE_CLOSE) appSpecificWsHandler("X");
    } else LOG_ERR("websocket receive failed with %s", esp_err_to_name(ret));
  }
  return ret;
}

void killSocket(int skt) {
  // user requested
  if (skt == -99) {
    skt = fdWs;
    fdWs = -1;
  }
  if (skt >= 0) {
    httpd_sess_trigger_close(httpServer, skt);
    delay(10);
  }
}

/*
static void https_server_user_callback(esp_https_server_user_cb_arg_t *user_cb) {
  LOG_DBG("Session created, socket: %d", user_cb->tls->sockfd);
}
*/

static esp_err_t customOrNotFoundHandler(httpd_req_t *req, httpd_err_code_t err) {
  // either handle WebDAV methods or report non existent URI
#if INCLUDE_WEBDAV
  if (strncmp(req->uri, WEBDAV, strlen(WEBDAV)) == 0) return handleWebDav(req) ? ESP_OK : ESP_FAIL;
#endif
  if (req->method == HTTP_OPTIONS) sendCrossOriginHeader(req);
  // For any other URI send 404 and close socket
  httpd_resp_send_404(req);
  return ESP_FAIL;
}

bool startWebServer() {
  esp_err_t res = ESP_FAIL;
  // Allocate chunk buffer, preferring internal DRAM to reduce latency during sendChunks
  if (!chunk) {
    // Check available internal DRAM (leaving a 4KB safety margin for other critical internal allocations)
    size_t freeInternalHeap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    
    if (freeInternalHeap >= (CHUNKSIZE + 4096)) { // 4KB safety margin check for other critical internal allocations
      chunk = (byte*)malloc(CHUNKSIZE); // Internal memory first, external fallback.
    } else if (psramFound()) {
      chunk = (byte*)ps_malloc(CHUNKSIZE);
    } else {
      chunk = (byte*)malloc(CHUNKSIZE); // Fallback if PSRAM is not available
    }
    
    if (!chunk) {
      LOG_ERR("Failed to allocate chunk buffer (%d bytes)", CHUNKSIZE);
      snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Failed to allocate web server chunk buffer");
      return false;
    }
  }
  if (httpServer) {
    httpd_stop(httpServer);
    httpServer = NULL;
  }
  
#if INCLUDE_CERTS
  if (useHttps) {
    // HTTPS server
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32P4
    config.httpd.stack_size = SERVER_STACK_SIZE;
#endif  
    config.prvtkey_pem = (const uint8_t*)serverCerts[0];
    config.prvtkey_len = strlen(serverCerts[0]) + 1;
    config.servercert = (const uint8_t*)serverCerts[1];
    config.servercert_len = strlen(serverCerts[1]) + 1;
  
    //config.user_cb = https_server_user_callback;
    config.httpd.server_port = HTTPS_PORT;
////config.backlog = 16;                 // Queue incoming connections during spikes
////config.open_timeout = 5;             // Close connections if no data is sent within 5s
    config.httpd.max_resp_headers = 16;		 // maximum number of headers in an HTTP response
    config.httpd.keep_alive_enable = true;     // Enable persistent connections
    config.httpd.keep_alive_idle = 10;         // Seconds before sending Keep-Alive probes
    config.httpd.keep_alive_interval = 5;      // Seconds between Keep-Alive probes
    config.httpd.lru_purge_enable = true; // close least used socket 
    config.httpd.close_fn = onClose;
    config.httpd.max_uri_handlers = MAX_HANDLERS;
    config.httpd.max_open_sockets = HTTP_CLIENTS + MAX_STREAMS;
    config.httpd.task_priority = HTTP_PRI;
    //config.httpd.uri_match_fn = httpd_uri_match_wildcard;
    res = httpd_ssl_start(&httpServer, &config);
  } else {
#else
  if (true) {
#endif
    // HTTP server
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32P4
    config.stack_size = SERVER_STACK_SIZE;
#endif
    config.server_port = HTTP_PORT;
////config.backlog = 16;             // Queue incoming connections during spikes
////config.open_timeout = 5;         // Close connections if no data is sent within 5s
    config.max_resp_headers = 16;		     // maximum number of headers in an HTTP response
    config.keep_alive_enable = true;     // Enable persistent connections
    config.keep_alive_idle = 10;         // Seconds before sending Keep-Alive probes
    config.keep_alive_interval = 5;      // Seconds between Keep-Alive probes
    config.lru_purge_enable = true;
    config.close_fn = onClose;
    config.max_uri_handlers = MAX_HANDLERS;
    config.max_open_sockets = HTTP_CLIENTS + MAX_STREAMS;
    config.task_priority = HTTP_PRI;
    //config.uri_match_fn = httpd_uri_match_wildcard;
    config.send_wait_timeout = 3;
    config.recv_wait_timeout = 5;
    res = httpd_start(&httpServer, &config);
  }
  httpd_uri_t indexUri = {.uri = "/", .method = HTTP_GET, .handler = indexHandler, .user_ctx = NULL};
  httpd_uri_t webUri = {.uri = "/web", .method = HTTP_GET, .handler = webHandler, .user_ctx = NULL};
  httpd_uri_t controlUri = {.uri = "/control", .method = HTTP_GET, .handler = controlHandler, .user_ctx = NULL};
  httpd_uri_t updateUri = {.uri = "/update", .method = HTTP_POST, .handler = updateHandler, .user_ctx = NULL};
  httpd_uri_t statusUri = {.uri = "/status", .method = HTTP_GET, .handler = statusHandler, .user_ctx = NULL};
  httpd_uri_t uploadUri = {.uri = "/upload", .method = HTTP_POST, .handler = uploadHandler, .user_ctx = NULL};
  httpd_uri_t wifiUri = {.uri = "/wifi", .method = HTTP_GET, .handler = setupHandler, .user_ctx = NULL};
  httpd_uri_t sseUri = {.uri = "/sse", .method = HTTP_GET, .handler = sseHandler, .user_ctx = NULL};
  httpd_uri_t wsUri = {.uri = "/ws", .method = HTTP_GET, .handler = wsHandler, .user_ctx = NULL, .is_websocket = true};
  httpd_uri_t sustainUri = {.uri = "/sustain", .method = HTTP_GET, .handler = appSpecificSustainHandler, .user_ctx = NULL};
  httpd_uri_t checkUri = {.uri = "/sustain", .method = HTTP_HEAD, .handler = appSpecificSustainHandler, .user_ctx = NULL};

  if (res == ESP_OK) {
    httpd_register_uri_handler(httpServer, &indexUri);
    httpd_register_uri_handler(httpServer, &webUri);
    httpd_register_uri_handler(httpServer, &controlUri);
    httpd_register_uri_handler(httpServer, &updateUri);
    httpd_register_uri_handler(httpServer, &statusUri);
    httpd_register_uri_handler(httpServer, &uploadUri);
    httpd_register_uri_handler(httpServer, &sseUri);
    httpd_register_uri_handler(httpServer, &wifiUri);
    httpd_register_uri_handler(httpServer, &wsUri);
    httpd_register_uri_handler(httpServer, &sustainUri);
    httpd_register_uri_handler(httpServer, &checkUri);
    httpd_register_err_handler(httpServer, HTTPD_404_NOT_FOUND, customOrNotFoundHandler);

    LOG_INF("Starting web server on port: %u", useHttps ? HTTPS_PORT : HTTP_PORT);
    LOG_INF("Remote server certificates %s checked", useSecure ? "are" : "not");
  #if INCLUDE_WEBDAV
    LOG_INF("Webdav server available");
  #endif
    if (DEBUG_MEM) {
      uint32_t freeStack = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
      LOG_INF("Task httpServer stack space %lu", freeStack);
    }
  } else snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Failed to start webserver %s", espErrMsg(res));
  if (!DBG_ON) esp_log_level_set("*", ESP_LOG_NONE); // suppress ESP_LOG_ERROR messages
  debugMemory("startWebserver");
  if (res != ESP_OK) {
    LOG_WRN("%s", startupFailure);
    return false;
  }
  return true;
}
