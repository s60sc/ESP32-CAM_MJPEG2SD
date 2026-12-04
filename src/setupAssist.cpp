
// Assist setup for new app installations
// original provided by gemi254
// 
// s60sc 2023, 2026

#include "appGlobals.h"

#if INCLUDE_CERTS

 /*

 To set app as HTTPS server, a server private key and public certificate are required
 Create keys and certificates using openssl tool
 On Windows, paste commands below into a Command Prompt (cmd) window

 Define app to have static IP address, and use this as variable substitution for openssl:
   set APP_IP="192.168.1.135"

 Create app server private key and public certificate:
   openssl req -nodes -x509 -sha256 -newkey rsa:2048 -subj "/CN=%APP_IP%" -addext "subjectAltName=IP:%APP_IP%" -extensions v3_ca -keyout prvtkey.pem -out servercert.pem -days 3660

 View server cert content:
   openssl x509 -in servercert.pem -noout -text

 Use app web page OTA Upload tab to copy servercert.pem and prvtkey.pem into ESP storage.

 Use of HTTPS is controlled on web page by option 'Use HTTPS' under Access Settings / Authentication settings or Edit Config / Network settings
 If the private key or public certificate is not loaded, the Use HTTPS setting is ignored.
 
 Enter `https://static_ip` to access the app from the browser. A security warning will be displayed as the certificate is self signed so untrusted. 
 To trust the certificate it needs to be installed on the device: 
 - open the Chrome settings page.
 - in the Privacy and security panel, expand the Security section, click on Manage certificates.
 - in the Certificate Manager panel, press Manage imported certificates from Windows
 - in the Certificates popup, select the Trusted Root Certification Authorities tab, click the Import... button to launch the Import Wizard.
 - click Next, on the next page, select Browse... All Files and locate the servercert.pem file.
 - click Next, then Finish, then in the Security Warning popup, click on Yes and another popup indicates that the import was successful.

 */

#ifndef CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC
#define CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC 1
#endif

/************************************************************************************************************/

#define PRVTKEY DATA_DIR "/prvtkey" ".pem"
#define SERVERCERT DATA_DIR "/servercert" ".pem"

char* serverCerts[2]; // private key, server key
#define NUM_CERTS 2

void loadCerts() {
  if (useHttps) {
    const char* certFiles[NUM_CERTS] = {PRVTKEY, SERVERCERT};
    for (int i = 0; i < NUM_CERTS; i++) {
      File file;
      if (STORAGE.exists(certFiles[i])) {
        file = STORAGE.open(certFiles[i], FILE_READ);
        if (!file || !file.size()) {
          LOG_WRN("Failed to load file %s", certFiles[i]);
          useHttps = false;
        } else {
          // load contents
          serverCerts[i] = psramFound() ? (char*)ps_malloc(file.size() + 1) : (char*)malloc(file.size() + 1); 
          size_t inBytes = file.read((uint8_t*)serverCerts[i], file.size());
          if (inBytes != file.size()) {
            LOG_WRN("File %s not correctly loaded", certFiles[i]);
            useHttps = false;
          }
        }
        file.close();
      } else {
        LOG_WRN("File %s not found", certFiles[i]);
        useHttps = false;
      }
    }
    if (!useHttps) LOG_WRN("HTTPS not available as server keys not loaded, using HTTP");
  }
}

#endif

/*****************************************************************/

TaskHandle_t checkDataHandle = NULL;
static bool abandonDL = false;

static bool wgetFile(const char* filePath) {
  // download required data file from github repository and store
  bool res = false;
  if (!STORAGE.exists(filePath)) {
    bool isSecure = false;
    NetworkClientSecure sclient;
    NetworkClient pclient;
    if (remoteServerConnect(sclient, GITHUB_HOST, HTTPS_PORT, SETASSIST)) isSecure = true;
    else if (remoteServerConnect(pclient, GITHUB_HOST, HTTP_PORT, SETASSIST)) isSecure = false;
    else return false; // failed to make connection

    char downloadURL[150];
    snprintf(downloadURL, 150, "%s%s", GITHUB_PATH, filePath);
    File f = STORAGE.open(filePath, FILE_WRITE);
    if (f) {
      HTTPClient https;
      if (isSecure) res = https.begin(sclient, GITHUB_HOST, HTTPS_PORT, downloadURL);
      else res = https.begin(pclient, GITHUB_HOST, HTTP_PORT, downloadURL);
      if (res) {
        LOG_INF("Downloading %s from %s over HTTP%s", filePath, downloadURL, isSecure ? "S" : "");
        int httpCode = https.GET();
        int fileSize = 0;
        if (httpCode == HTTP_CODE_OK) {
          fileSize = https.writeToStream(&f);
          if (fileSize <= 0) {
            LOG_WRN("Download failed: writeToStream - %s", https.errorToString(fileSize).c_str());
            httpCode = 0;
          } else LOG_INF("Downloaded %s, size %s", filePath, fmtSize(fileSize));       
        } else LOG_WRN("Download failed, error: %s", https.errorToString(httpCode).c_str());    
        https.end();
        f.close();
        if (httpCode == HTTP_CODE_OK) {
          if (!strcmp(filePath, CONFIG_FILE_PATH)) doRestart("Config file downloaded");
          res = true;
        } else {
          LOG_WRN("HTTP Get failed with code: %d", httpCode);
          STORAGE.remove(filePath);
#ifdef CONFIG_IDF_TARGET_ESP32
          // ESP32 devices may no longer have enough memory for HTTPS connection on this app due to increasing size of arduino-esp32 core memory footprint
          if (httpCode == 301) abandonDL = true;
#endif
        }
      }
    } else LOG_WRN("Open failed: %s", filePath);
    isSecure ? remoteServerClose(sclient) : remoteServerClose(pclient);
  } else res = true;
  return res;
}

static void checkDataFilesTask(void* parameter) {
  // try and get get each remote file in turn
  wgetFile(COMMON_JS_PATH); 
  delay(100);
  wgetFile(INDEX_PAGE_PATH);
  delay(100);
  appDataFiles(); 
  if (abandonDL) {
    snprintf(startupFailure, SF_LEN, STARTUP_FAIL "Insufficient memory to download /data folder files, OTA files from local folder");
    LOG_WRN("%s", startupFailure);
  } else doRestart("Restart after web file download");
  vTaskDelete(NULL);
}

static bool checkFilePresent(const char* filePath) {
  if (STORAGE.exists(filePath)) {
    // if file exists but is empty, delete it to allow re-download
    File f = STORAGE.open(filePath, FILE_READ);
    size_t fSize = f.size();
    f.close();
    if (!fSize) STORAGE.remove(filePath);
  }
  return STORAGE.exists(filePath);
}

void checkDataFiles() {
  // check if required files have been downloaded
  if (abandonDL) dataFilesChecked = true;
  else {
    bool res = true;
    if (strlen(GITHUB_PATH)) { 
      res = checkFilePresent(COMMON_JS_PATH);
      if (res) res = checkFilePresent(INDEX_PAGE_PATH);
      if (!res) {
        if (WiFi.status() == WL_NO_SSID_AVAIL || WiFi.status() == WL_DISCONNECTED) LOG_WRN("Need to connect to AP to setup router");
        else if (WiFi.status() != WL_CONNECTED) snprintf(startupFailure, SF_LEN, STARTUP_FAIL "No internet connection to download files");
        else if (checkDataHandle == NULL) {
          // separate transient download task due to TLS memory usage 
          LOG_INF("Download web files then restart");
          xTaskCreate(&checkDataFilesTask, "checkDataFilesTask", CHECK_STACK_SIZE, NULL, CHECK_PRI, &checkDataHandle);
        }
        if (startupFailure[0]) LOG_WRN("%s", startupFailure);
      } // else no download needed if GITHUB_PATH not defined
    }
    if (res) dataFilesChecked = true;
  }
}

const char* setupPage_html = R"~(
<!doctype html>
<html>
<head>
<meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>Application setup</title>
<style>
  body{background-color:#e0f7fa;font-family:Arial,sans-serif}
  .dropdown{position:relative;display:inline-block;width:calc(100%)}
  .dropdown-content{display:none;position:absolute;background-color:#fff;width:100%;box-shadow:0 8px 16px 0 rgba(0,0,0,0.2);z-index:1;overflow:hidden;white-space:nowrap}
  .dropdown-content div,.dropdown-content button{color:black;padding:12px 16px;text-decoration:none;display:flex;justify-content:space-between;align-items:center;width:100%;border:0;background:0;cursor:pointer}
  .dropdown-content div:hover,.dropdown-content button:hover{background-color:#f1f1f1}
  .network-details{display:flex;align-items:center;gap:8px}
  .signal-icon{width:16px;height:16px;background-image:url('data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAGAAAAAQCAMAAADeZIrLAAAAJFBMVEX///8AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAADHJj5lAAAAC3RSTlMAIjN3iJmqu8zd7vF8pzcAAABsSURBVHja7Y1BCsAwCASNSVo3/v+/BUEiXnIoXkoX5jAQMxTHzK9cVSnvDxwD8bFx8PhZ9q8FmghXBhqA1faxk92PsxvRc2CCCFdhQCbRkLoAQ3q/wWUBqG35ZxtVzW4Ed6LngPyBU2CobdIDQ5oPWI5nCUwAAAAASUVORK5CYII=');background-size:96px 16px;position:absolute;right:16px}
  .wpa-text{position:absolute;right:64px;font-size:.3em}
  .encryption-icon{position:absolute;right:32px;font-size:1em}
  .input{width:calc(100% - 32px);padding:12px 16px;border:1px solid #ccc;border-radius:4px;box-sizing:border-box;display:inline-block}
  .center-button{display:flex;justify-content:center}
  .styled-button{background-color:#007bff;color:white;border:0;padding:10px 20px;text-align:center;text-decoration:none;display:inline-block;font-size:16px;margin:4px 2px;cursor:pointer;border-radius:4px}
  .styled-button:hover{background-color:#0056b3}
</style>
</head>
<script>
let ssidList=[];

function fetchSSIDs(){
  const ssidSelect=document.getElementById('ST_SSID');
  ssidSelect.placeholder='Loading...';
  const scanButton=document.getElementById('scan-button');
  if(scanButton){scanButton.textContent='Scanning...';scanButton.disabled=true;}

  fetch('/wifi').then(response=>response.json()).then(data=>{
    ssidList=data.networks;
    updateDropdown();
    ssidSelect.placeholder='Select SSID from dropdown';
    if(scanButton){scanButton.textContent='Scan';scanButton.disabled=false;}
  }).catch(error=>{console.error('Error fetching SSIDs:',error);
  ssidSelect.placeholder='Select SSID from dropdown';
  if(scanButton){scanButton.textContent='Scan';scanButton.disabled=false;}
  });
}

function updateDropdown(){
  const dropdownContent=document.getElementById('dropdown-content');
  dropdownContent.innerHTML='';
  let longestSSID='';
  ssidList.forEach(network=>{if(network.ssid.length>longestSSID.length){longestSSID=network.ssid;}});
  const tempElement=document.createElement('span');
  tempElement.style.visibility='hidden';
  tempElement.style.whiteSpace='nowrap';
  tempElement.textContent=longestSSID;
  document.body.appendChild(tempElement);
  const dropdownWidth=tempElement.offsetWidth+100;
  document.body.removeChild(tempElement);
  dropdownContent.style.width=`${dropdownWidth}px`;
  ssidList.forEach(network=>{
    let signalStrength;
    if(network.strength>=-65){signalStrength=4;}
    else if(network.strength>=-75){signalStrength=3;}
    else if(network.strength>=-85){signalStrength=2;}
    else if(network.strength>=-95){signalStrength=1;}
    else{signalStrength=0;}
    const div=document.createElement('div');
    const encryptionStatus=network.encryption==='Open'?'🔓':'🔒';
    div.innerHTML=`<span>${network.ssid}</span><div class="network-details"><span class="encryption-icon">${encryptionStatus}</span><span class="signal-icon"style="background-position: -${signalStrength * 16}px 0;"alt="Signal Strength"></span></div>`;div.onclick=()=>{document.getElementById('ST_SSID').value=network.ssid;dropdownContent.style.display='none';};
    dropdownContent.appendChild(div);
  });
  const scanButton=document.createElement('button');
  scanButton.id='scan-button';
  scanButton.textContent='Scan';
  scanButton.classList.add('center-button');
  scanButton.onclick=fetchSSIDs;
  dropdownContent.appendChild(scanButton);
}

function toggleDropdown(){
  const dropdownContent=document.getElementById('dropdown-content');
  dropdownContent.style.display=dropdownContent.style.display==='block'?'none':'block';
}

function hideDropdown(event){
  const dropdownContent=document.getElementById('dropdown-content');
  if(!event.target.closest('.dropdown')){dropdownContent.style.display='none';}

}

function Config(){
  if(!window.confirm('This will reboot the device to activate new settings.'))return false;
  fetch('/control?ST_SSID='+encodeURI(document.getElementById('ST_SSID').value)).then(r=>{
    console.log(r);
    return fetch('/control?ST_Pass='+encodeURI(document.getElementById('ST_Pass').value))}).then(r=>{console.log(r);
    return fetch('/control?save=1')}).then(r=>{console.log(r);
    return fetch('/control?reset=1')}).then(r=>{console.log(r);
  });
  return false;
}

window.onload=fetchSSIDs;
document.addEventListener('click',hideDropdown);
</script>
<body>
<br>
<center>
<table border=0>
<tr>
<th colspan=3>Wifi setup..</th>
</tr>
<tr>
<td colspan=3></td>
</tr>
<tr>
<td colspan=3>
<label for=ST_SSID>SSID</label>
<div class=dropdown>
<input id=ST_SSID name=ST_SSID placeholder=Loading... class=input onclick=toggleDropdown() autocomplete=off>
<div id=dropdown-content class=dropdown-content></div>
</div>
</td>
</tr>
<tr>
<td colspan=3>
<label for=ST_Pass>Password</label>
<input id=ST_Pass name=ST_Pass length=64 placeholder="Router password" class=input autocomplete=off>
</td>
</tr>
<tr>
<td colspan=3></td>
</tr>
<tr>
<td colspan=3 align=center>
<button type=button class=styled-button onClick="return Config()">Connect</button>
<button type=button class=styled-button onclick=window.location.reload()>Cancel</button>
</td>
</tr>
</table>
<br /><br /><a href=/web?OTA.htm><button class=styled-button>OTA
Update</button></a>
</center>
</body>
</html>
)~";

const char* otaPage_html = R"~(
<!DOCTYPE html>
<html>
  <head>
    <title>OTA</title>
    <style>
      html body {height: 100%;}
      body {
        font-family: Helvetica  !important;
        background: #181818;
        color: WhiteSmoke;
        font-size: 1rem;; 
      }
    </style>
  </head>
  <body>
    <br>
    <h3>Upload data file or bin file to ESP32</h3>
    <br>
    <a href="javascript:history.back()" style="color: WhiteSmoke;">Go Back</a>
    <br><br><br>
    <form id="upload_form" enctype="multipart/form-data" method="post">
      <input type="file" name="otafile" id="otafile" onchange="otaUploadFile()"><br>
      <br>
      <progress id="progressOta" value="0" max="100" style="width:200px;"></progress>%
      <h3 id="status"></h3>
      <p id="loaded_n_total"></p>
    </form>
    
    <script>
      const defaultPort = window.location.protocol == 'http:' ? 80 : 443; 
      const webPort = !window.location.port ? defaultPort : window.location.port; // in case alternative ports specified
      const webServer = window.location.protocol + '//' + document.location.hostname + ':' + webPort;
      const $ = document.querySelector.bind(document);
   
      async function otaUploadFile() {
        // notify server to start ota 
        let file = $("#otafile").files[0];
        const response = await fetch('/control?startOTA=' + file.name);
        if (response.ok) {
          // submit file for uploading
          let xhr = new XMLHttpRequest();
          xhr.upload.addEventListener("progress", progressHandler, false);
          xhr.addEventListener("load", completeHandler, false);
          xhr.addEventListener("error", errorHandler, false);
          xhr.addEventListener("abort", abortHandler, false);
          xhr.open("POST", webServer +  '/upload');
          xhr.send(file);
        } else alert(response.status + ": " + response.statusText); 
      }

      function progressHandler(event) {
        $("#loaded_n_total").innerHTML = "Uploaded " + event.loaded + " of " + event.total + " bytes";
        let percent = (event.loaded / event.total) * 100;
        $("#progressOta").value = Math.round(percent);
        $("#status").innerHTML = Math.round(percent) + "% transferred";
        if (event.loaded  == event.total) $("#status").innerHTML = 'Uploaded, wait for completion result';
      }

      function completeHandler(event) {
        $("#status").innerHTML = event.target.responseText;
        $("#progressOta").value = 0;
      }

      function errorHandler(event) {
        $("#status").innerHTML = "Upload Failed";
        $("#progressOta").value = 0;
      }

      function abortHandler(event) {
        $("#status").innerHTML = "Upload Aborted";
        $("#progressOta").value = 0;
      }
    </script>
  </body>
</html>
)~";

const char* failPageS_html = R"~(
<!DOCTYPE html>
<html>
  <head>
    <title>Startup Failure</title>
    <script>
      function getLog() {
        fetch('/control?displayLog=1')
        .then(response => response.text())
        .then(logdata => { document.getElementById('appLog').innerText = logdata;})
        .catch(error => alert('Error fetching log:', error));
      }
    </script>
  </head>
  <body>
    <h2>
)~";

const char* failPageE_html = R"~(
    </h2>
    <h3><a href="#" onclick="getLog(); return false;"><button class=styled-button>Check log</button></a></h3>
    <h3><a href=/control?reset=1><button class=styled-button>Reboot ESP after fix</button></a></h3>
    <h3><a href=/web?OTA.htm><button class=styled-button>OTA Update</button></a></h3>
    <div id="appLog"></div>
  </body>
</html>
)~";
