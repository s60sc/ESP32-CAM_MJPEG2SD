
        // s60sc 2023 - 2026
        // with ideas from @rjsachse

        /*********** initialisation  ***********/

        'use strict'

        const isSecure = window.location.protocol == 'https:' ? true : false;
        const defaultPort = window.location.protocol == 'https:' ? 443 : 80;
        const webPort = !window.location.port ? defaultPort : window.location.port;
        const baseHost = document.location.hostname;
        const webHost = window.location.protocol + "//" + baseHost;
        const webServer = webHost + ":" + webPort;
        const wsServer = (isSecure ? "wss" : "ws") + "://" + baseHost + ":" + webPort + "/ws";

        const wsSkt = [null, null];
        const wsServers = [wsServer, null];
        let hbTimer = null;
        let refreshTimer = null;
        let updateData = {}; // receives json for status data as key val pairs
        let statusData = {}; // stores all status data as key val pairs
        let cfgGroupNow = -1;
        const CLASS = 0;
        const ID = 1;
        const $ = document.querySelector.bind(document);
        const $$ = document.querySelectorAll.bind(document);
        const baseFontSize = parseInt(getComputedStyle(document.documentElement).fontSize);
        const root = getComputedStyle($(':root'));
        const bigThumbSize = parseFloat(root.getPropertyValue('--bigThumbSize')) * baseFontSize;
        const smallThumbSize = parseFloat(root.getPropertyValue('--smallThumbSize')) * baseFontSize;
        let isImmed = false;
        let pageVisible = true;
        let logType = 0;
        let isBuilt = false; // for one off build of Main tab

        async function initialise() {
          try {
            await sleep(500);
            addButtons();
            addRangeData();
            if (doCustomInit) customInit();
            setListeners();
            doLoadStatus ? loadStatus("") : configStatus(false); 
            startEventSource();
            initWebSocket(0);
            if (doRefreshTimer && refreshTimer == null) refreshStatus();
          } catch (error) {
            showLog("Initialise -  " + error.message);
            alert("Initialise - " + error.message);
          } 
        }

        /*********** websocket and SSE functions ***********/
        
        function applyMessageData(msgData) {
          if (msgData instanceof ArrayBuffer) processBuffer(msgData); // app specific
          else if (typeof msgData === 'string') {
            let data = msgData.trim();
            if (data.startsWith("{")) {
              // json data
              try {
                const { type, payload } = JSON.parse(data);
                handlers[type] ? handlers[type](payload) : console.warn("No WS handler for", type);
              } catch (err) {
                console.error("Invalid WS JSON:", data, err);
              }
            } else if (data.startsWith("#")) customSvrMsg(data);
            else {
              if (data.endsWith("\n")) data = data.slice(0, -1); // remove newline
              if (data.endsWith("~")) {
                data = data.slice(0, -1); // remove alert msg indicator
                showAlert(data);
              }
              showLog(data, false);
            }
          }
        }
        
        function applyMessageCmd(msgData) {
          customSvrMsg(msgData);
        }

        // JSON handlers
        const handlers = {
          update: (payload) => {
              updateData = payload;
              let filter = updateData.cfgGroup;
              delete updateData.cfgGroup;
              if (filter == "-1") updateStatus(); // status update
              else buildTable(updateData, filter); // format received config json into html table
          },
          ustatus: (payload) => {
            updateData = payload;
            updateStatus();
          }
        };


        // define websocket handling
        function initWebSocket(index) {
          if (doInitWebSocket) {
            if (wsSkt[index] == null && wsServers[index] != null) {
              wsSkt[index] = new WebSocket(wsServers[index]);
              wsSkt[index].binaryType = "arraybuffer";
              wsSkt[index].onopen = function(event) {
                // connect to websocket server
                showLog("Connect to " + wsServers[index] + " on " + index);
                if (index == 0 && doCustomSync) customSync();
                if (doHeartbeat && !hbTimer) heartbeat();
              }
              wsSkt[index].onmessage = onMessage;
              wsSkt[index].onerror = function(error) {
                showLog("WS Error: " + error.reason);
              }
              wsSkt[index].onclose = async function(event) {
                await sleep(200);
                showLog("Disconnected " + wsServers[index] + " on " + index + " : " + event.code + ' - ' + event.reason);
                wsSkt[index] = null;
                // event.codes:
                //   1006 if server not available, or another web page is already open
                //   1005 if closed from app
                if (pageVisible) setTimeout(() => initWebSocket(index), 100); 
              }
            }
            return wsSkt[index] ? true : false;
          }
        }

        // process received WS message
        function onMessage(messageEvent) {
          applyMessageData(messageEvent.data);
        }

        const waitForOpenWs = (socket) => {
          return new Promise((resolve, reject) => {
            const maxNumberOfAttempts = 10;
            const intervalTime = 100; // ms
            let currentAttempt = 0;
            const interval = setInterval(() => {
              if (currentAttempt > maxNumberOfAttempts - 1) {
                clearInterval(interval);
                reject(new Error('Maximum number of WS attempts exceeded'));
              } else if (socket.readyState === WebSocket.OPEN) {
                clearInterval(interval);
                resolve();
              }
              currentAttempt++;
            }, intervalTime);
          });
        };
        
       function sendWsMsg(msg, index = 0) {
          if (!doInitWebSocket) return false;
          if (wsSkt[index] == null) initWebSocket(index);
          if (wsSkt[index] == null) return false;
          if (wsSkt[index].readyState !== WebSocket.OPEN) {
            try {
              waitForOpenWs(wsSkt[index]);
              wsSkt[index].send(msg);
            } catch (error) {
              showLog("Websocket " + index + " - " + error.message);
              return false;
            }
          } else wsSkt[index].send(msg);
          return true;
        }

        // periodically check that ws connection is still up
        function heartbeat() {
          hbTimer = setInterval(function() {
            wsSkt.forEach((element, index) => {
              if (wsSkt[index] && wsSkt[index].readyState === WebSocket.OPEN) sendWsMsg('H', index);
            });
          }, heartbeatInterval);
        }
        
        let eventSource = null;

        // handle Server Sent Events
        function startEventSource() {
          if (doInitSSE) {
            if (eventSource) {
              eventSource.close();
              eventSource = null;
            }
            // Create a new EventSource instance, pointing to the server's endpoint
            console.log("sse " + webServer + '/sse');
            eventSource = new EventSource(webServer + '/sse');

            // Listen for the 'open' event when the connection is established
            eventSource.addEventListener('open', function(event) {
              console.log('SSE connection opened.');
            });

            // Listen for unspecified events from the server (no 'event' string)
            eventSource.addEventListener('message', (event) => {
              console.log("No event specified: " + event.data);
            });

            eventSource.addEventListener('log', (event) => {
              // update log
              applyMessageData(event.data);
            });
            
            eventSource.addEventListener('cmd', (event) => {
              // server command
              applyMessageCmd(event.data);
            });
            
            // unhandled events
            eventSource.onerror = (err) => {
              // 0 = CONNECTING (browser is auto-retrying), 1 = OPEN, 2 = CLOSED (fatal, won't retry)
              if (eventSource && eventSource.readyState === EventSource.CLOSED) {
                console.warn("SSE connection closed, reconnecting...");
                setTimeout(() => { if (!document.hidden) startEventSource(); }, 5000); // reopened on visible
              }
            }
          }
        }

        window.addEventListener('beforeunload', () => {
          if (eventSource) {
            eventSource.close();
            eventSource = null;
          }
        });

        /*********** page layout functions ***********/

        function openTab(e) {
          // control tab viewing
          if (!e.name) return;
          $$('.tabcontent').forEach(el => { el.style.display = "none"; });
          $('#' + e.name).style.display = "inherit";  
          $$('.tablinks').forEach(el => {el.classList.remove("active");});
          e.classList.add("active");
          try {
            if (e.name == 'mainPage') show($('#main'));
            else hide($('#main'));
          } catch {}
        }

        function accordian(accId) {
          // accordian buttons to show / hide elements
          const panel = $('#' + accId);
          if (panel.style.display === "inherit") panel.style.display = "none";
          else panel.style.display = "inherit";
        }

        function rangeSlider(el, isPos = true, statusVal = null) {
          // update range slider marker position and value 
          const rangeVal = el.parentElement.children.rangeVal;
          if (statusVal != null) rangeVal.textContent = statusVal;
          const currVal = isPos ? parseFloat(el.value) : parseFloat(rangeVal.innerHTML);
          const minval = parseFloat(el.min);
          const maxval = parseFloat(el.max);
          const decPlaces = (el.step > 0 && el.step < 1) || el.step == 'any' ? 1 : 0;
          if (el.classList.contains('logslider')) {
            // range value is logarithmic
            const minlog = Math.log(minval);
            const maxlog = Math.log(maxval) ;
            const scale = (maxlog - minlog) / (maxval - minval);
            // if isPos then get value from slider positional change by user, else set slider position from initial value.
            if (isPos) rangeVal.innerHTML = Math.exp((currVal - minval) * scale + minlog).toFixed(decPlaces);
            else el.value = minval + ((currVal == 0 ? 0 : Math.log(currVal)) - minlog) / scale; 
          } else {
            el.value = parseFloat(currVal).toFixed(decPlaces);
            rangeVal.innerHTML = el.value;
          }
          el.setAttribute('value', rangeVal.innerHTML);

          // position of range marker relative to slider thumb
          const rangeThumbSize = el.classList.contains('bigThumb') ? bigThumbSize : smallThumbSize;
          let markerRange = el.offsetWidth - rangeThumbSize;
          let position = markerRange * (el.value - minval) / (maxval - minval); 

          // calculate absolute marker position for orientation of slider
          if (el.classList.contains('vertical')) {
            rangeVal.style.top = el.offsetTop + markerRange/2 - position + 'px';
            rangeVal.style.left = el.offsetLeft + markerRange/2 - (rangeVal.offsetWidth - rangeThumbSize)/2 + 'px'; // 
          } else if (el.classList.contains('vertInv')) {
            rangeVal.style.top = el.offsetTop + position - markerRange/2 + 'px';
            rangeVal.style.left = el.offsetLeft + markerRange/2 - (rangeVal.offsetWidth - rangeThumbSize)/2 + 'px';
          } else rangeVal.style.left = el.offsetLeft + position - (rangeVal.offsetWidth - rangeThumbSize)/2 + 'px'; // default horizontal
        }

        const rangeObserver = new IntersectionObserver ( function(entries) {
          // recalc each range slider that becomes visible
            entries.forEach(el => { if (el.isIntersecting === true) rangeSlider(el['target']); });
          }, { threshold: [0] }
        );
        $$('input[type=range]').forEach(el => { rangeObserver.observe(el); });

        const logObserver = new IntersectionObserver (entries => {
          // refresh log when becomes visible
          entries.forEach(entry => { if (entry.isIntersecting === true) getLog(); });
        }); 
        logObserver.observe($('#appLog'));

        function addButtons() {
          // add commmon buttons to relevant sections
          $$('.addButtons').forEach(el => {
            el.innerHTML = '<section id="buttons">'
              +'<button id="save" style="float:right;" value="1">Save Settings</button>'
              +'<button id="reset" style="float:right;" value="1">Reboot ESP</button>'
            +'</section><br>'
          });
        }

        function addRangeData() {
          // add labelling for rangle sliders
          $$('input[type="range"]').forEach(el => {
            if (el.classList.contains('vertical')) el.style.transform = 'rotate(270deg)'; 
            else if (el.classList.contains('vertInv')) el.style.transform = 'rotate(90deg)';
            if (!el.classList.contains('ignore')) {
              if (!isDefined(el.parentElement.children.rangeMin)) el.insertAdjacentHTML("beforebegin", '<div name="rangeMin"/>'+el.min+'</div>'); 
              el.insertAdjacentHTML("afterend", '<div name="rangeVal">'+el.value+'</div>');
              if (!isDefined(el.parentElement.children.rangeMax)) el.insertAdjacentHTML("afterend", '<div name="rangeMax"/>'+el.max+'</div>');
            }
            rangeSlider(el, false);
          });
        } 

        /*********** data processing functions ***********/

        async function loadStatus(specifier) {
          // request and load current status from app
          const response = await fetch(webServer+'/status'+specifier);
          if (response.ok) {
            updateData = await response.json();
            updateStatus();
            await sleep(1000);
          } else alert("loadStatus - " + response.status + ": " + response.statusText);  
        }

        function refreshStatus() {
          // refresh status at required interval
          refreshTimer = setInterval(function() {
            if (document.hidden) return; // local change: no polling while the page is not visible
            doLoadStatus ? loadStatus("?q") : configStatus(true);
          }, refreshInterval);
        }

        function updateStatus() {
          // replace each existing value with new received value, using key name to match html tag id
          Object.entries(updateData).forEach(([key, value]) => {
            const el = document.getElementById(key);
            if (el) {
              const nodeName = el.nodeName;
              if (nodeName === 'text') el.textContent = value; // svg button
              else if (nodeName === 'DIV' && el.classList.contains('displayonly')) el.textContent = value; // display text
              else if (nodeName === 'INPUT' && !el.classList.contains('nochange')) {
                // input fields
                if (el.type === 'checkbox') el.checked = !!Number(value);
                else if (el.type === 'range') el.setAttribute('value', value);
                else if (el.type === 'option') el.selected = true;
                else el.value = value;
              }
              else if (nodeName === 'TD') el.textContent = value; // table data
              else if (nodeName === 'SELECT' && !el.classList.contains('nochange')) el.value = value;
            } else {
               // Fallback for radio buttons which use name instead of id
               const radios = document.getElementsByName(key);
               if (radios.length > 0) {
                 radios.forEach(r => { if (r.value == value) r.checked = true; }); // radio button group
               }
            }
            statusData[key] = value;
            processStatus(ID, key, value, false);
          });
          $$('input[type=range]').forEach(el => {rangeSlider(el, false, el.getAttribute('value'));});  // initialise range sliders
        }

        async function sendUpdates(doAction) {
          // Validate AP_Pass before sending
          const apPassInput = $('#AP_Pass');
          if (apPassInput) {
            const errorMessage = validateApPassword(apPassInput.value.trim());
            if (errorMessage) {
              showInputError(apPassInput, errorMessage);
              showAlert('Invalid AP password - ' + errorMessage);
              return;
            }
          } 
          // send bulk updates to app as json 
          statusData['action'] = doAction;
          const response = await fetch(webServer + '/update', {
            method: 'POST', 
            headers: {'Content-Type': 'application/json'},
            body: JSON.stringify(statusData),
          });
          if (!response.ok) alert("sendUpdates - " + response.status + ": " + response.statusText); 
        } 

        /*********** utility functions ***********/

        // Function to validate AP password
        function validateApPassword(password) {
          password = password.trim();
          if (/^\*+$/.test(password)) return ''; // ignore if asterisks
          const minLength = 8;
          const maxLength = 63;
          const validAscii = /^[\x20-\x7E]*$/; // Printable ASCII characters only
          const strongPassword = /^(?=.*[A-Za-z])(?=.*\d)[\x20-\x7E]+$/; // At least one letter and one number

          if (password.length == 0) return ''; // clear password
          if (password.length < minLength) {
            return 'Password must be at least 8 characters long.';
          }
          if (password.length > maxLength) {
            return 'Password cannot exceed 63 characters.';
          }
          if (!validAscii.test(password)) {
            return 'Password must contain only printable ASCII characters.';
          }
          if (!strongPassword.test(password)) {
            return 'Password must include at least one letter and one number.';
          }
          return ''; // Valid password
        }

        // Display error messages below input fields
        function showInputError(inputEl, errorMessage) {
          let errorEl = inputEl.nextElementSibling;
          if (!errorEl || !errorEl.classList.contains('error-message')) {
            errorEl = document.createElement('div');
            errorEl.classList.add('error-message');
            errorEl.style.color = 'red';
            errorEl.style.fontSize = '0.8em';
            inputEl.parentElement.appendChild(errorEl);
          }
          errorEl.textContent = errorMessage;
        }

        function debounce(func, timeout = 500){
          // debounce rapid clicks to prevent unnecessary fetches
          let timer;
          return (...args) => {
            clearTimeout(timer);
            timer = setTimeout(() => { func.apply(this, args); }, timeout);
          };
        }

        const debounceSendControl = debounce((key, value) => sendControl(key, value));

        function sleep(ms) {
          return new Promise(resolve => setTimeout(resolve, ms));
        }

        async function fetchRetry(url, options, interval, timeout) {
          let response;
          let retries = Math.ceil(timeout / interval);
          while (retries--) {
            try {
              response = await fetch(url, options);
              if (response.ok) {
                sleep(interval);
                return response;
              }
            } catch {}
            await new Promise((resolve) => setTimeout(resolve, interval));
          }
          return response;
        }

        function hide(el) {
          el.classList.add('hidden')
          el.style.display = "none";
        }

        function show(el) {
          el.classList.remove('hidden')
          el.style.display = "";
        }

        function disable(el) {
          el.classList.add('disabled');
          el.disabled = true;
        }

        function enable(el) {
          el.classList.remove('disabled');
          el.disabled = false;
        }

        function disableRangeSlider(el) {;
          const rangeVal = el.parentElement.children.rangeVal;
          const itemInactiveColor =  getComputedStyle(rangeVal).getPropertyValue('--itemInactive');
          rangeVal.style.background = itemInactiveColor;
          el.classList.add('disabled');
        }

        function enableRangeSlider(el) {;
          const rangeVal = el.parentElement.children.rangeVal;
          const itemInactiveColor =  getComputedStyle(rangeVal).getPropertyValue('--buttonReady');
          rangeVal.style.background = itemInactiveColor;
          el.classList.remove('disabled');
        }

        function isActive(el) {
          return el.classList.contains('active') ? true : false;
        }

        function isHidden(el) {
           return el.classList.contains("hidden") ? true : false;
        }

        function isDefined(variable) {
          return (typeof variable === 'undefined' || variable === null ) ? false : true;
        }

        function escapeHtml(text) {
          // local change: device data (log lines, config values) may contain attacker supplied text
          return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;').replace(/'/g, '&#39;');
        }

        let alertTimer = null;
        function showAlert(value) {
          // Strip "[timestamp ALERT @ file:line] " prefix if present from SSE log line
          const cleanMsg = String(value).replace(/^\[[^\]]*\]\s*/, '').trim();
          $('#alertText').textContent = cleanMsg;
          if (typeof onAlertMessage === 'function') onAlertMessage(cleanMsg);
          if (alertTimer) clearTimeout(alertTimer);
          alertTimer = setTimeout(() => { $('#alertText').textContent = ""; }, 6000);
        }

        async function saveChanges(resetMsg = "User requested restart") {
          // Validate AP_Pass before saving
          const apPassInput = $('#AP_Pass');
          if (apPassInput) {
            const errorMessage = validateApPassword(apPassInput.value.trim());
            if (errorMessage) {
              showInputError(apPassInput, errorMessage);
              showAlert('Cannot save settings: Invalid AP password.');
              return;
            }
          }
          // save change and reboot
          await sleep(100);
          sendControl('save', 1);
          await sleep(1000);
          sendControl('reset', resetMsg);
        }

        function dbg(msg) {
          console.log('***** '+msg);
        }

        function dbgTrail(msg) {
          // get trail of function calls
          dbg(msg);
          const stackTrace = new Error().stack;
          console.log("Function call trail: " + stackTrace);
        }

        function clearLog() {
          if (window.confirm('This will delete all log entries. Are you sure ?')) { 
            $('#appLog').innerHTML = "";
            sendControl("resetLog", "1");
          }
        }

        const MAX_LOG_LINES = 500; // local change: bound the log viewer
        let logGeneration = 0;

        async function getLog() {
          // request display of stored log file, rendered in one go
          // local change: a newer request (Refresh, System, tab switch) supersedes an older one
          const gen = ++logGeneration;
          const log = $('#appLog');
          const requestURL = logType == 0 ? '/control?displayLog=1' : '/web?log.txt';
          try {
            const response = await fetch(encodeURI(requestURL));
            if (gen !== logGeneration) return;
            if (response.ok) {
              const logData = await response.text();
              if (gen !== logGeneration) return;
              const lines = logData.split("\n").filter(line => line.length);
              log.innerHTML = "";
              lines.slice(-MAX_LOG_LINES).forEach(line => appendLogLine(log, line));
              log.scrollTop = log.scrollHeight;
            } else showAlert("getLog - " + response.status + ": " + response.statusText);
          } catch (err) {
            if (gen === logGeneration) showAlert("getLog - " + err.message);
          }
        }

        function checkTime(value) {
          // sync browser time with app
          const now = new Date();
          let nowUTC = Math.floor(now.getTime() / 1000);
          let timeDiff = Math.abs(nowUTC - value);  
          if (timeDiff > 5) sendControl("clockUTC", nowUTC); // 5 secs 
        }

        function setTz(value) {
          $('#timezone').value = value;
          sendControl('timezone', value);
          return false;
        }

        /*********** command processing ***********/

        function setListeners() {
          // click events
          document.addEventListener("click", function (event) {
            const e = event.target;
            // svg rect elements, use id of its following text node
            if (e.nodeName == 'rect') processStatus(ID, e.nextElementSibling.id, 1);
            // tab buttons, use name as target id 
            else if (e.classList.contains('tablinks')) openTab(e);
            // other buttons
            else if (e.tagName == 'BUTTON') processStatus(ID, e.id, e.value);
            // navigation and presentation icons
            else if (e.tagName == 'NAV' || e.tagName == 'DIV') processStatus(CLASS, e.classList.value, e.id);
            else if (e.nodeName == 'INPUT') {
              if (e.type === 'button') processStatus(ID, e.id, e.value);
              else {/*ignore*/}
            }
            else if (e.nodeName == 'SELECT') {/*ignore*/}
          });

          // change events
          document.addEventListener("change", function (event) {
            const e = event.target;
            const value = e.value.trim();
            const et = event.target.type;
            // input fields of given class 
            if (e.nodeName == 'INPUT') {
              if (e.id === 'AP_Pass') {
                // Validate AP password
                const errorMessage = validateApPassword(value);
                showInputError(e, errorMessage);
                // Only send valid passwords
                if (!errorMessage) {
                  processStatus(ID, e.id, value);
                }
              }
              else if (e.type === 'checkbox') processStatus(ID, e.id, e.checked ? 1 : 0);
              else if (et === 'button' || et === 'file') processStatus(ID, e.id, 1);
              else if (et === 'radio') { if (e.checked) processStatus(ID, e.name, value); } 
              else if (et === 'range') processStatus(ID, e.id, e.parentElement.children.rangeVal.innerHTML); 
              else if (e.hasAttribute('id')) processStatus(ID, e.id, value);
            }
            else if (e.tagName == 'SELECT') processStatus(ID, e.id, value);
          });

          // input events
          document.addEventListener("input", function (event) {
            const e = event.target;
            if (e.type === 'range') {
              rangeSlider(e);
              // for element with class='immed' send data for processing immediately
              if (e.classList.contains('immed')) {
                isImmed = true;
                processStatus(ID, e.id, e.parentElement.children.rangeVal.innerHTML);
              }
            }
          });

          // user command entered on Log tab
          document.addEventListener("keydown", function (event) {
            if (event.target.id == 'txtCmd') {
              let keyPress = event.keyCode || event.which;
              if (keyPress == 13) sendWsCmd();
            }
          });

          // move away from browser tab
          document.addEventListener('visibilitychange', () => {
            if (document.hidden) closedTab(false); // app specific
          });
          
          // recalc range marker positions 
          window.addEventListener('resize', function (event) {
            $$('input[type=range]').forEach(el => { rangeSlider(el); });
          });

          // Close connections on page visibility change
          document.addEventListener('visibilitychange', function () {
            if (document.visibilityState === 'hidden') {
              // User has switched tabs or minimized the window
              pageVisible = false;
              wsServers.forEach((element, index) => {
                if (wsServers[index] != null && wsSkt[index]) {
                  sendWsMsg('K', index);
                  wsSkt[index].close();
                }
              });
              // free the device's single SSE socket while nobody is looking
              if (eventSource) {
                eventSource.close();
                eventSource = null;
              }
              closedTab(true); // app specific
            } else {
              // page visible, reopen websocket(s)
              pageVisible = true;
              wsServers.forEach((element, index) => {
                if (wsServers[index] && !wsSkt[index]) initWebSocket(index);
              });
              // lreopen the live log and refresh once
              if (doInitSSE && !eventSource) startEventSource();
              if (!doLoadStatus) configStatus(true);
            }
          });

        }

        function sendWsCmd() {
          // send user input text command to websocket server
          const txt = $('#txtCmd');
          let line = txt.value;
          if (line != "" && ws !== undefined) {
            sendCmd(line);
            txt.value = "";
            txt.focus();
          } else showLog("No command or no connection");
        }

        function sendCmd(reqStr) {
          sendWsMsg(reqStr);
          showLog("Cmd: " + reqStr);
        }

        function showLog(reqStr, fromUser = true) {
          const date = new Date();
          // add timestamp to received text if generated by browser
          let logText = fromUser ? "[" + date.toLocaleTimeString() + " Web] " : "";
          logText += reqStr;
          // append to log display as its own element, keep the last MAX_LOG_LINES lines
          const log = $('#appLog');
          if (!log) return;
          // auto scroll new entry unless scroll bar is not at bottom
          const bottom = 2 * baseFontSize;// 2 lines
          const atBottom = Math.abs(log.scrollHeight - log.clientHeight - log.scrollTop) < bottom;
          appendLogLine(log, logText);
          while (log.childElementCount > MAX_LOG_LINES) log.removeChild(log.firstElementChild);
          if (atBottom) log.scrollTop = log.scrollHeight;
          console.log(logText);
        }

        function isAlignedLine(line) {
          // tables and lists from System info (no "[time function]" prefix) are
          // aligned with spaces: task table "| ... |", partition table, pin list, "-----" rules
          if (!line.trim() || /^\[\d/.test(line)) return false;
          return /^\s|^\||^-{5,}/.test(line) || / {2,}\S/.test(line);
        }

        function appendLogLine(log, line) {
          // normal lines wrap; consecutive aligned lines go in one block that keeps its columns
          // and scrolls sideways on its own, instead of wrapping into an unreadable table
          const lineEl = document.createElement('div');
          lineEl.innerHTML = colorise(line);
          if (!isAlignedLine(line)) {
            log.appendChild(lineEl);
            return;
          }
          let block = log.lastElementChild;
          if (!block || !block.classList.contains('log-pre')) {
            block = document.createElement('div');
            block.className = 'log-pre';
            log.appendChild(block);
          }
          block.appendChild(lineEl);
        }

        function colorise(line) {
          // color message according to its type
          // escape first, log lines can contain host names or URLs chosen by others
          const text = escapeHtml(line);
          let colorVar = "";
          if (line.substring(0, 25).includes("WARN")) colorVar = "warnColor";
          else if (line.substring(0, 25).includes("ERROR")) colorVar = "errColor";
          else if (line.substring(0, 25).includes("DEBUG")) colorVar = "dbgColor";
          //else if (line.substring(0, 25).includes("CHECK")) colorVar = "chkColor";
          if (colorVar.length > 0) {
            const color = root.getPropertyValue('--' + colorVar).trim();
            return '<b style="color:' + color + '">' + text + '</b>';
          } else return text;
        }

        function sendWsUpdates(doAction) {    
          // get each required update element and obtain id/name and value into array to send as json 
          let jarray = {};
          jarray["action"] = doAction;
          $$('.update-action').forEach(el => {
            if (el.nodeName == "INPUT") jarray[el.getAttribute('id')] = el.value.trim();
          });
          sendCmd('U' + JSON.stringify(jarray));
        }

        async function sendControl(key, value) {
          // send only  
          if (value != null) {
            const encodedValue = encodeURIComponent(value).replace(/#/g, '%23');
            try {
              const response = await fetch(encodeURI("/control?" + key + "=") + encodedValue);
              if (!response.ok) showAlert("Setting " + key + " not applied - " + response.status + ": " + response.statusText);
            } catch (err) {
              if (key != 'reset') showAlert("Setting " + key + " not sent - device not reachable");
            }
          }
        }
        
        async function sendControlSave(key, value, resetMsg) {
          // send and save 
          sendControl(key, value);
          saveChanges(resetMsg);
        }

        async function sendControlResp(key, value) {
          // send and apply response
          const encodedValue = encodeURIComponent(value).replace(/#/g, '%23');
          const response = await fetch(encodeURI("/control?" + key + "=") + encodedValue);
          if (response.ok) {
            updateData = await response.json();
            updateStatus();
          } else alert("sendControlResp - " + response.status + ": " + response.statusText);  
        }

        /*********** config functions ***********/

        async function getConfig(cfgGroup) {
          // request config json for selected group
          // local change: no alert() popups from the 5 s poll; an unreachable device just retries
          let configData;
          try {
            const response = await fetch('/status?123456789' + cfgGroup);
            if (!response.ok) {
              showAlert("getConfig - " + response.status + ": " + response.statusText);
              return;
            }
            configData = await response.json();
          } catch (err) {
            return;
          }
          if (isDefined($('.config-group#Main'+cfgGroup)) && isBuilt) {
            // apply to existing Main tab table
            updateData = configData;
            updateStatus();
          }
          else buildTable(configData, cfgGroup); // format received json into html table with data
        }

        function buildTable(configData, cfgGroup) {
          // dynamically build table of editable settings
          // local change: values are escaped (they may contain text chosen by others), optional
          // app specific display order (tableOrder) and section headers (tableSections)
          isBuilt = true; // Main tab only built once as content refreshed
          const divShowData = isDefined($('.config-group#Main'+cfgGroup)) ? $('.config-group#Main'+cfgGroup) : $('.config-group#Cfg');
          divShowData.innerHTML = "";
          if (cfgGroupNow == cfgGroup) {
            cfgGroupNow = -1; // toggle off existing config table
            return;
          }
          // setup different config table
          cfgGroupNow = cfgGroup;
          // json holds a key:value, labkey:label, typkey:type triple per setting
          const entries = Object.entries(configData).filter(([key]) => key != "cfgGroup");
          const items = [];
          for (let i = 0; i + 2 < entries.length; i += 3) {
            items.push({key: entries[i][0], val: String(entries[i][1]), label: String(entries[i + 1][1]),
              type: String(entries[i + 2][1]), pos: i});
          }
          const order = (typeof tableOrder !== 'undefined' && tableOrder[configData.cfgGroup]) ? tableOrder[configData.cfgGroup] : [];
          const rank = item => { const r = order.indexOf(item.key); return r < 0 ? order.length + item.pos : r; };
          items.sort((a, b) => rank(a) - rank(b));
          const sections = (typeof tableSections !== 'undefined') ? tableSections : {};
          const table = document.createElement("table");
          // Create table header row from heading names
          const colHeaders = ['Setting Name', 'Setting Value'];
          const hr = table.insertRow(-1);
          colHeaders.forEach(h => {
            const th = document.createElement("th");
            th.textContent = h;
            hr.appendChild(th);
          });
          items.forEach(item => {
            // insert optional section header row before this key
            if (sections[item.key]) {
              const secRow = table.insertRow(-1);
              secRow.className = 'section-header';
              const secCell = secRow.insertCell(-1);
              secCell.colSpan = 2;
              secCell.textContent = sections[item.key];
            }
            if (typeof stackedKeys !== 'undefined' && stackedKeys.includes(item.key)) {
              // app specific: label row + full width field row (long values such as URLs)
              const lr = table.insertRow(-1);
              lr.className = 'stack-label';
              const lc = lr.insertCell(-1);
              lc.colSpan = 2;
              lc.textContent = item.label;
              const ir = table.insertRow(-1);
              ir.className = 'stack-input';
              const ic = ir.insertCell(-1);
              ic.colSpan = 2;
              ic.innerHTML = configInputHtml(item.key, item.val, item.type);
              return;
            }
            const tr = table.insertRow(-1);
            tr.insertCell(-1).textContent = item.label; // label for setting
            tr.insertCell(-1).innerHTML = configInputHtml(item.key, item.val, item.type);
          });
          // add the newly created table at placeholder
          divShowData.appendChild(table);
        }

        function configInputHtml(key, val, type) {
          // get input field type and build html, every interpolated value is escaped
          const k = escapeHtml(key);
          const v = escapeHtml(val);
          let html = '';
          let valCntr = 0;
          switch (type.charAt(0)) {
            case 'A': // action button
              return '<svg class="svgCols nochange"><rect class="buttonRect" tabindex="0"/><text id="' + k + '" class="btnText" text-anchor="start" dominant-baseline="middle">' + v + '</text></svg>';
            case 'B': // B:lab1:lab2:etc
              // radio button group
              type.substring(2).split(":").forEach(opt => {
                html += escapeHtml(opt) + '<input type="radio" class="configItem" name="' + k + '" value="' + valCntr +
                  (val == valCntr ? '" checked>' : '">');
                valCntr++;
              });
              return html;
            case 'C':
              // format checkbox as slider
              return '<div class="switch"><input type="checkbox" class="configItem" id="' + k + '" value="' + v + '"' + (val == 1 ? ' checked' : '') + '>'
                + '<label class="slider" for="' + k + '"></label></div>';
            case 'D': // display only
              return '<input type="text" class="configItem readonly-field" id="' + k + '" value="' + v + '" readonly>';
            case 'L': // binary string input
              return `<input type="text" oninput="this.value = this.value.replace(/[^01]/g, '')" placeholder="0101..." class="configItem" id="` + k + `" value="` + v + `" >`;
            case 'N': // number input
              return '<input type="number" class="configItem" id="' + k + '" value="' + v + '" >';
            case 'R': { // R:min:max:step
              // format number as range slider 
              const range = type.substring(2).split(":").map(escapeHtml);
              return '<div class="input-group"><input type="range" class="configItem" id="' + k + '" min="' + range[0] + '" max="' + range[1]
                + '" step="' + range[2] + '" value="' + v + '"><div name="rangeVal">' + v + '</div></div>';
            }
            case 'S': 
              // drop down select
              html = '<select id="' + k + '" class="selectField">';
              type.substring(2).split(":").forEach(opt => {
                html += '<option value="' + valCntr + '" ' + (val == valCntr ? 'selected="selected"' : '') + '>' + escapeHtml(opt) + '</option>';
                valCntr++;
              });
              return html + '</select>';
            case 'T': // text input
              return '<input type="text" class="configItem" id="' + k + '" value="' + v + '" autocomplete="off" autocapitalize="off" spellcheck="false">';
            case 'X': // text input field not updated by app
              return '<input type="text" class="configItem nochange" id="' + k + '" value="' + v + '" >';
            default:
              showAlert("Unhandled config input type " + type);
              return '';
          }
        }


       /************** Hub ****************/

      // create image elements with the saved IPs on page load
      async function createImageElements(ipAddresses) {
        const container = document.getElementById('imageContainer');
        container.innerHTML = ''; // Clear existing content

        // Convert the array of IP addresses into individual IPs
        for (const ip of ipAddresses) {
          // Create a container div for each image
          const ipContainer = document.createElement('div');
          ipContainer.classList.add('ipContainer');
          // Create an image element
          const hubImg = document.createElement('img');
          hubImg.classList.add('hubImg');
          // Set the source attribute to request image
          hubImg.src = `http://${ip}`;
          // Set an alt attribute for accessibility
          hubImg.alt = `No Image`;

          // Create a remove button for each container
          const removeButton = document.createElement('span');
          removeButton.classList.add('removeButton');
          removeButton.classList.add('iconSize');
          removeButton.innerHTML = '×';
          removeButton.onclick = function (event) {
            event.stopPropagation(); // Prevent container click from triggering at the same time
            // Remove the IP from local storage, remove the IP container, and update images
            const updatedIPs = removeFromLocalStorage(ip);
            container.removeChild(ipContainer);
            createImageElements(updatedIPs);
          };

          // Create a text element to display the IP address overlay
          const ipUrl = document.createElement('span');
          ipUrl.classList.add('ipUrl');
          ipUrl.textContent = ip;
          ipUrl.style.display = 'none';
          const ipText = document.createElement('span');
          ipText.classList.add('ipText');
          let ipStr = ip;
          const index = ip.indexOf('/');
          if (index !== -1) ipStr = ip.substring(0, index);
          ipText.textContent = ipStr;

          // Append the image, IP text, and remove button to the container
          ipContainer.appendChild(ipUrl);
          ipContainer.appendChild(ipText);
          ipContainer.appendChild(removeButton);
          ipContainer.appendChild(hubImg);
          removeButton.style.position = 'absolute';
          removeButton.style.top = '0';
          removeButton.style.right = '0';

          // Add click event listener to each container for fetching the web page for the IP address
          ipContainer.onclick = function () {
            window.open(`http://${ipStr}`, '_blank');
          };

          // Append the container to the main image container
          container.appendChild(ipContainer);
        }
      }

      function refreshAllContainers(uniq = false) {
        const containers = document.querySelectorAll('.ipContainer');
        containers.forEach((container) => {
          const ip = container.querySelector('.ipUrl').textContent;
          const hubImg = container.querySelector('img');
          hubImg.src = `http://${ip}`;
          if (uniq) hubImg.src += Date.now();
        });
      }

      // Function to create remote device image link when the "Add IP" button is clicked
      function addIP() {
        const ipInput = document.getElementById('ipInput');
        const ipAddresses = localStorage.getItem('enteredIPs') ? JSON.parse(localStorage.getItem('enteredIPs')) : [];

        // Add the entered IP to the array if not already present
        let newIP = ipInput.value.trim();
        if (newIP !== '' && !ipAddresses.some(item => item.includes(newIP))) {
          // if only ip address supplied then add default URI, otherwise use supplied URL
          if (newIP.indexOf('/') == -1) newIP += '/control?hub=${Date.now()';
          ipAddresses.push(newIP);
          localStorage.setItem('enteredIPs', JSON.stringify(ipAddresses));
          // Call the function to create image elements with the updated IP addresses
          createImageElements(ipAddresses);
          // Clear the input field
          ipInput.value = '';
        }
      }

      // Function to remove an IP from local storage
      function removeFromLocalStorage(ip) {
        const ipAddresses = localStorage.getItem('enteredIPs') ? JSON.parse(localStorage.getItem('enteredIPs')) : [];
        const updatedIPs = ipAddresses.filter(existingIP => existingIP !== ip);
        // Update local storage with the modified array
        localStorage.setItem('enteredIPs', JSON.stringify(updatedIPs));
        return updatedIPs;
      }

      // Function to clear local storage
      function clearLocalStorage() {
        const ipAddresses = localStorage.getItem('enteredIPs') ? JSON.parse(localStorage.getItem('enteredIPs')) : [];
        localStorage.removeItem('enteredIPs');
        createImageElements(ipAddresses); // Update images after clearing local storage
      }

      // Retrieve and populate the input field with the saved IPs on page load
      const hubObserver = new IntersectionObserver (entries => {
        // refresh hub when becomes visible
        entries.forEach(entry => { if (entry.isIntersecting) {
          const savedIPs = localStorage.getItem('enteredIPs');
          const ipAddresses = savedIPs ? JSON.parse(savedIPs) : [];
          createImageElements(ipAddresses);
        }});
      }); 
      const deviceHubEl = document.getElementById('DeviceHub');
      if (deviceHubEl) hubObserver.observe(deviceHubEl);


      /*********************** Browser Mic & Speaker *********************/

      // Windows needs to allow microphone use in Microphone Privacy Settings:
      //
      // In Microphone Properties / Advanced, check bit depth and sample rate:
      // - normally 16 bit 48kHz, if not change inSampleRate below
      //
      // chrome needs to allow access to mic from insecure (http) site:
      // Go to : chrome://flags/#unsafely-treat-insecure-origin-as-secure
      // Enter following URL in box: http://<app_ip_address>
      //
      // Speaker use needs no additional settings

      let audioContextMic;
      let audioContextSpkr;
      let micStream;
      let inSampleRate = 48000; // see notes above
      let outSampleRate = 16000; // PCM output to speaker
      let Resample;
      let pcmNode;
      let audioTimeout;
      let audioBuffer = [];
      const sendSize = 320; // Size of int16 buffer to send (20ms)
      const TIMEOUT_DURATION = 1000; // 1 seconds, adjust as needed

      function createMicAudioWorkletScript(sampleRateRatio) {
        return `
          class Resample extends AudioWorkletProcessor {
            constructor() {
              super();
              this.sampleRateRatio = ${sampleRateRatio};
              this.port.onmessage = this.handleMessage.bind(this);
            }
            
            handleMessage(event) {
              if (event.data.type === 'stop') {
                this.port.close(); // Close the worklet port for future messages
                return;
              }
            }

            resampleAudio(inputChannel) {
              // resample 16 bit input rate to required output rate kHz
              const outputLength = Math.round(inputChannel.length / this.sampleRateRatio);
              const resampledData = new Int16Array(outputLength);
              let outputIndex = 0;
              let clampedIndex;
              for (let i = 0; i < outputLength; i++) {
                if (this.sampleRateRatio != 1) {
                  const inputIndex = Math.round(i * this.sampleRateRatio);
                  // Clamp the input index to avoid potential out-of-bounds access
                  clampedIndex = Math.min(inputIndex, inputChannel.length - 1);
                } else clampedIndex = i;
                // convert float values -1 : 1 to 16 bit integers
                resampledData[outputIndex++] = inputChannel[clampedIndex] * 0x8000;
              }
              return resampledData;
            }

            process(inputs, outputs, parameters) {
              const inputChannel = inputs[0][0];
              if (!inputChannel || !inputChannel.length) return true; // empty data
              
              const resampledData = this.resampleAudio(inputChannel);
              this.port.postMessage(resampledData);
              return true;
            }
          }
          registerProcessor("resample", Resample);
        `;
      }

      async function runMic(index) {
        // start browser mic
        const sampleRateRatio = inSampleRate / outSampleRate;
        const audioWorkletScript = createMicAudioWorkletScript(sampleRateRatio);
        try {
          if (!audioContextMic || audioContextMic.state === 'closed') audioContextMic = new AudioContext({ sampleRate: inSampleRate });
          if (!audioContextMic.audioWorklet) alert('Mic: AudioWorklet not supported in this browser/environment');
          else {
            micStream = await navigator.mediaDevices.getUserMedia({ audio: { noiseSuppression: true, echoCancellation: true, autoGainControl: true } });
            const source = audioContextMic.createMediaStreamSource(micStream);
            const delayNode = audioContextMic.createDelay();
            delayNode.delayTime.value = 1; // 100ms delay
            await audioContextMic.audioWorklet.addModule('data:text/javascript;base64,' + btoa(audioWorkletScript));
            Resample = new AudioWorkletNode(audioContextMic, "resample");
            source.connect(Resample).connect(delayNode).connect(audioContextMic.destination);
            // send mic data to app
            if (Resample) Resample.port.onmessage = function(event) {
              // buffer data into 20ms chunks
              const inputDataArray = new Int16Array(event.data);
              audioBuffer.push(...inputDataArray);
              if (audioBuffer.length >= sendSize) {
                const bufferToSend = new Int16Array(audioBuffer.splice(0, sendSize));
                // send audio, but drop if cant send else lag will occur
                if (wsSkt[index] && wsSkt[index].readyState === WebSocket.OPEN) {
                  wsSkt[index].send(bufferToSend);
                  // display average microphone signal level
                  const sum = bufferToSend.reduce((accumulator, currentValue) => accumulator + Math.abs(currentValue), 0);
                  showMicLevel(sum / bufferToSend.length / 0x1000);
                }
              }
            }
          }
        } catch (error) {
          alert("Browser needs mic security exception for " + baseHost + ", " + error.message);
        }
      }

      function showMicLevel(fraction) {
        const canvas = $('#micLevel');
        const ctx = canvas.getContext('2d');
        ctx.fillStyle = getComputedStyle(document.documentElement).getPropertyValue('--chkColor').trim();
        function draw() {
          const fillWidth = fraction * canvas.width;
          ctx.clearRect(0, 0, canvas.width, canvas.height);  // Clear
          ctx.fillRect(0, 0, fillWidth, canvas.height); 
          requestAnimationFrame(draw);
        }
        draw();
      }

      async function closeMic(index) {
        // close down browser mic
        if (wsSkt[index] != null) sendWsMsg('X', index);
        if (micStream) {
          micStream.getTracks().forEach(track => track.stop()); // Close the microphone stream
          micStream = null;
        }
        if (Resample && Resample.port) Resample.port.postMessage({ type: 'stop' }); // Send stop message
        if (Resample) Resample.disconnect();
        Resample = null;
        if (audioContextMic && audioContextMic.state !== 'closed') {
          audioContextMic.close().then(() => {});
        }
        await sleep(500);
        showMicLevel(0);
      }
      
      function createSpkrAudioWorkletScript() {
        return `
          class PCMProcessor extends AudioWorkletProcessor {
            constructor() {
              super();
              this.buffer = new Float32Array(0);
              this.endPending = false;
              this.port.onmessage = this.handleMessage.bind(this);
            }

            handleMessage(event) {
              const d = event.data;

              // control messages
              if (!(d instanceof ArrayBuffer)) {
                if (d && d.type === 'end') this.endPending = true;
                else if (d && d.type === 'clear') {
                  this.buffer = new Float32Array(0);
                  this.endPending = false;
                }
                return;
              }

              // audio data
              const int16Array = new Int16Array(d);
              const float32Array = new Float32Array(int16Array.length);
              for (let i = 0; i < int16Array.length; i++) float32Array[i] = int16Array[i] / 0x8000;
              const newBuffer = new Float32Array(this.buffer.length + float32Array.length);
              newBuffer.set(this.buffer);
              newBuffer.set(float32Array, this.buffer.length);
              this.buffer = newBuffer;
            }

            process(inputs, outputs) {
              const channel = outputs[0][0];
              const requiredSize = channel.length;

              if (this.buffer.length >= requiredSize) {
                channel.set(this.buffer.subarray(0, requiredSize));
                this.buffer = this.buffer.subarray(requiredSize);
              } else if (this.endPending && this.buffer.length > 0) {
                // final partial block: play the tail instead of dropping it
                channel.fill(0);
                channel.set(this.buffer);
                this.buffer = new Float32Array(0);
              } else {
                channel.fill(0);
              }

              // server has finished sending AND everything has been output
              if (this.endPending && this.buffer.length === 0) {
                this.endPending = false;
                this.port.postMessage({ type: 'drained' });
              }

              return true;
            }
          }

          registerProcessor('pcmProcessor', PCMProcessor);
        `;
      }
      
      async function runSpkr(index) {
        // start browser speaker output
        if (!audioContextSpkr || audioContextSpkr.state === 'closed') audioContextSpkr = new AudioContext({ sampleRate: outSampleRate });
        const audioWorkletScript = createSpkrAudioWorkletScript();
        if (!audioContextSpkr.audioWorklet) alert('Speaker: AudioWorklet not supported in this browser/environment');
        else {
          await audioContextSpkr.audioWorklet.addModule('data:text/javascript;base64,' + btoa(audioWorkletScript));
          pcmNode = new AudioWorkletNode(audioContextSpkr, 'pcmProcessor');
          pcmNode.connect(audioContextSpkr.destination);

          pcmNode.port.onmessage = (e) => {
            if (e.data.type === 'drained') {
              // last sample has been handed to the audio graph; allow for hardware output latency
              const latencyMs = (audioContextSpkr.outputLatency || audioContextSpkr.baseLatency || 0) * 1000;
              setTimeout(() => customSvrMsg("#P2"), latencyMs);
            }
          };

          initWebSocket(index);
        }
      }
      
      function spkrClosed() {
        // if speaker still active, close it when audio output finished
        if (pcmNode) pcmNode.port.postMessage({ type: 'end' });
        return !pcmNode;
      }

      async function outputSpkr(audioData) {
        // Output incoming PCM data from websocket to browser audio output
        if (pcmNode) pcmNode.port.postMessage(audioData);
      }

      function closeSpkr(index) {
        // close down browser speaker
        if (pcmNode) {
          pcmNode.disconnect();
          pcmNode = null;
        }
        if (audioContextSpkr && audioContextSpkr.state !== 'closed') {
          audioContextSpkr.close().then(() => {});
        }
      }
