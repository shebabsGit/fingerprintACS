#include <WiFiS3.h>
#include <Adafruit_Fingerprint.h>
#include <EEPROM.h>
#include "fingerprint.h"

#include <RTC.h>            // Built-in RTC library for Uno R4 WiFi
#include <NTPClient.h>      // NTP client library
#include <WiFiUdp.h>        // UDP for NTP communication

// Function declarations (so loop() knows about these functions)
void sendLoginPage(WiFiClient& client, String errorMsg = "");
void sendControlPanel(WiFiClient& client);

// Initialize fingerprint sensor on hardware Serial1 (pins 18/19 on Uno R4 WiFi)
Adafruit_Fingerprint finger = Adafruit_Fingerprint(&Serial1);


// Admin session tracking
bool loggedIn = false;
String sessionCookie = "";

// Session timeout
unsigned long lastActivity = 0;
const unsigned long SESSION_TIMEOUT = 300000;  // 5 minutes (adjust as needed)

//Admin Credentials
const String ADMIN_USERNAME = "admin";
const String ADMIN_PASSWORD = "password123";

// Login attempt limiting
int failedAttempts = 0;
unsigned long lockoutUntil = 0;
const int MAX_FAILED_ATTEMPTS = 5;
const unsigned long LOCKOUT_DURATION = 300000;  // 5 mins


// Ultrasonic sensor pins
const int echoPin = 5;
const int trigPin = 6;


// My WiFi credentials
const char* ssid = "YOUR_WIFI_SSID";           // WiFi name
const char* password = "YOUR_WIFI_PASSWORD";   // WiFi password

// NTP and RTC
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 0, 60000);  // UTC, update every 60 seconds
bool timeSynced = false;

// Create WiFi server on port 80
WiFiServer server(80);

// Global pointer to current WiFi client for responses
WiFiClient* currentClient = nullptr;

// Flag to indicate if SSE streaming is active
bool useSSE = false;

// Synchronize RTC with NTP server
void syncRTCWithNTP() {
    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("Syncing time with NTP server...");
        timeClient.update();
        unsigned long unixTime = timeClient.getEpochTime();
        Serial.print("Unix time from NTP: ");
        Serial.println(unixTime);
        
        RTCTime timeToSet = RTCTime(unixTime);
        RTC.setTime(timeToSet);
        
        RTCTime currentTime;
        RTC.getTime(currentTime);
        Serial.println("RTC set successfully");
        timeSynced = true;
    }
}

unsigned long getCurrentTimestamp() {
    if (!timeSynced) {
        return millis();  // Fallback to millis()
    }
    RTCTime currentTime;
    RTC.getTime(currentTime);
    return currentTime.getUnixTime();
}

void setup() {
    // Initialize serial communication
    Serial.begin(115200);  // For debugging
    Serial1.begin(57600);  // For fingerprint sensor
    finger.begin(57600);

    // Initialize ultrasonic sensor pins
    pinMode(trigPin, OUTPUT);
    pinMode(echoPin, INPUT);

    // Initialize EEPROM for logging
    EEPROM.begin();

    delay(1000);

    // Initialize fingerprint sensor
    Serial.println("\n=== Fingerprint Sensor Initialization ===");
    if (!finger.verifyPassword()) {
        Serial.println("Fingerprint sensor not found! Check connections.");
    } else {
        Serial.println("Fingerprint sensor ready!");
        finger.getTemplateCount();
        Serial.print("Sensor contains "); 
        Serial.print(finger.templateCount);
        Serial.println(" templates");
    }

    

    // Connect to WiFi
    Serial.println("\n=== WiFi Connection ===");
    Serial.print("Connecting to WiFi: ");
    Serial.println(ssid);
    
    WiFi.begin(ssid, password);
    
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 30) {
        delay(1000);
        Serial.print(".");
        attempts++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        delay(5000);
        Serial.println("\nWiFi connected!");
        Serial.print("Arduino IP address: ");
        Serial.println(WiFi.localIP());

        // Initialize RTC
        RTC.begin();
        Serial.println("RTC initialized");

        // Sync time with NTP
        syncRTCWithNTP();
        
        // Start the server
        server.begin();
        Serial.println("Server started on port 80");
        Serial.println("\nUse these URLs from your phone:");
        Serial.println("   http://" + WiFi.localIP().toString() + "/HELP");
        Serial.println("   http://" + WiFi.localIP().toString() + "/LIST");
        Serial.println("   http://" + WiFi.localIP().toString() + "/ADD,5");
        Serial.println("   http://" + WiFi.localIP().toString() + "/DELETE,5");
        Serial.println("   http://" + WiFi.localIP().toString() + "/SEARCH");
        Serial.println("   http://" + WiFi.localIP().toString() + "/COUNT");
    } else {
        Serial.println("\nWiFi connection failed!");
        Serial.println("   Check your SSID and password");
    }
    
    Serial.println("\n=== System Ready ===");
}

bool isLockedOut() {
    if (lockoutUntil > 0 && millis() < lockoutUntil) {
        // Still locked out
        unsigned long remaining = (lockoutUntil - millis()) / 1000;
        Serial.print("System locked out for ");
        Serial.print(remaining);
        Serial.println(" more seconds");
        return true;
    } else if (lockoutUntil > 0 && millis() >= lockoutUntil) {
        // Lockout expired, reset attempts
        lockoutUntil = 0;
        failedAttempts = 0;
        Serial.println("Lockout expired, attempts reset");
    }
    return false;
}

void loop() {
    // Check for session timeout
    if (loggedIn && (millis() - lastActivity) > SESSION_TIMEOUT) {
        loggedIn = false;
        Serial.println("Session timeout - user automatically logged out");
    }

    // Check for incoming WiFi clients
    WiFiClient client = server.available();
    
    if (client) {
        Serial.println("\nNew client connected");
        currentClient = &client;  // Set the current client for responses
        
        String request = "";
        String method = "";
        String url = "";
        String postData = "";
        
        // Wait for data with timeout
        unsigned long timeout = millis() + 5000;
        while (client.connected() && !client.available() && millis() < timeout) {
            delay(1);
        }

        // Read the first line of the request
        if (client.available()) {
            request = client.readStringUntil('\r');
            Serial.println("Request: " + request);
            
            // Parse method and URL
            if (request.indexOf("GET ") == 0) {
                method = "GET";
                int start = request.indexOf("GET /") + 5;
                int end = request.indexOf(" HTTP/");
                url = request.substring(start, end);
            }
            else if (request.indexOf("POST ") == 0) {
                method = "POST";
                int start = request.indexOf("POST /") + 6;
                int end = request.indexOf(" HTTP/");
                url = request.substring(start, end);
                
                // Read headers to find Content-Length
                int contentLength = 0;
                while (client.connected() && client.available()) {
                    String line = client.readStringUntil('\r');
                    if (line == "\n" || line == "") break;
                    
                    if (line.indexOf("Content-Length:") >= 0) {
                        contentLength = line.substring(line.indexOf(":") + 1).toInt();
                    }
                }
                
                // Read POST data
                postData = "";
                while (client.available()) {
                    postData += (char)client.read();
                }
            }

            Serial.println("Method: " + method);
            Serial.println("URL: "+ url);

            // Handle POST /login
            if (method == "POST" && url == "login") {

                // Check if locked out
                if (isLockedOut()) {
                    String errorMsg = "Too many failed attempts. System locked for 5 minutes.";
                    sendLoginPage(client, errorMsg);
                    client.stop();
                    currentClient = nullptr;
                    return;
                }
                
                String username = "";
                String password = "";
                
                int userStart = postData.indexOf("username=");
                if (userStart >= 0) {
                    userStart += 9;
                    int userEnd = postData.indexOf("&", userStart);
                    if (userEnd == -1) userEnd = postData.length();
                    username = postData.substring(userStart, userEnd);
                }
                
                int passStart = postData.indexOf("password=");
                if (passStart >= 0) {
                    passStart += 9;
                    password = postData.substring(passStart);
                    password.trim();
                    
                    Serial.println("Password: '" + password + "'");
                }
                
                username.trim();
                
                if (username == ADMIN_USERNAME && password == ADMIN_PASSWORD) {
                    // Login successful - reset attempts
                    failedAttempts = 0;
                    lockoutUntil = 0;
                    loggedIn = true;
                    lastActivity = millis();
                    client.println("HTTP/1.1 302 Found");
                    client.println("Location: /");
                    client.println("Connection: close");
                    client.println();
                } else {
                    // Login failed - increment counter
                    failedAttempts++;

                    // Log failed attempt
                    String clientIP = client.remoteIP().toString();
                    logFailedLogin(username, clientIP);

                    // Check if reached max attempts
                    if (failedAttempts >= MAX_FAILED_ATTEMPTS) {
                        lockoutUntil = millis() + LOCKOUT_DURATION;
                        String errorMsg = "Too many failed attempts. System locked for 5 minutes.";
                        sendLoginPage(client, errorMsg);
                        Serial.println("SYSTEM LOCKED - Too many failed login attempts");
                    } else {
                        int remaining = MAX_FAILED_ATTEMPTS - failedAttempts;
                        String errorMsg = "Invalid username or password. " + String(remaining) + " attempts remaining.";
                        sendLoginPage(client, errorMsg);
                    }
                }
                client.stop();
                currentClient = nullptr;
                return;
            }
            
            // Handle GET / (root)
            if (method == "GET" && url == "") {
                if (loggedIn) {
                    lastActivity = millis();
                    sendControlPanel(client);
                } else {
                    sendLoginPage(client);
                }
                client.stop();
                currentClient = nullptr;
                return;
            }
            
            // Handle GET /LOGOUT
            if (method == "GET" && url == "LOGOUT") {
                loggedIn = false;
                sendLoginPage(client);
                client.stop();
                currentClient = nullptr;
                return;
            }
            
            // Handle favicon.ico (silent ignore)
            if (url == "favicon.ico") {
                client.stop();
                currentClient = nullptr;
                return;
            }
            
            // Handle API commands (SEARCH, ADD, LIST, COUNT, DELETE, etc.)
            if (method == "GET" && url.length() > 0 && url != "favicon.ico") {
                // CHECK IF LOGGED IN
                if (!loggedIn) {
                    // "Unauthorized" response
                    client.println("HTTP/1.1 401 Unauthorized");
                    client.println("Content-Type: application/json");
                    client.println("Connection: close");
                    client.println();
                    client.println("{\"status\":\"error\",\"message\":\"Session expired, please login again\"}");
                    client.stop();
                    currentClient = nullptr;
                    return;
                }
                lastActivity = millis();
                
                // Process the fingerprint command (only if logged in)
                Serial.println("Command: " + url);
                
                // Check if this is an ADD or SEARCH command (needs streaming)
                useSSE = (url == "SEARCH") || (url == "ADD") || url.startsWith("ADD,") || url.startsWith("add,");

                client.println("HTTP/1.1 200 OK");
                if (useSSE) {
                    client.println("Content-Type: text/event-stream");
                    client.println("Cache-Control: no-cache");
                    client.println("Connection: keep-alive");
                } else {
                    client.println("Content-Type: application/json");
                    client.println("Connection: close");
                }

                client.println("Access-Control-Allow-Origin: *");
                client.println("Access-Control-Allow-Methods: GET");
                client.println();

                // Process the fingerprint command
                handleFingerprintCommand(url);
                
                useSSE = false;  // Reset flag
                
                client.stop();
                currentClient = nullptr;
                return;
            }
        }
        
        currentClient = nullptr;
        delay(10);
        client.stop();
        Serial.println("Client disconnected");
    }

    // Check ultrasonic sensor every 200ms
    static unsigned long lastUltrasonicCheck = 0;
    if (millis() - lastUltrasonicCheck > 200) {
        checkUltrasonicAndLog();
        lastUltrasonicCheck = millis();
    }

    delay(10);
}

// Function to set current client (called from fingerprint.cpp)
void setCurrentClient(WiFiClient* client) {
    currentClient = client;
}

// Function to get current client (called from fingerprint.cpp)
WiFiClient* getCurrentClient() {
    return currentClient;
}

// Function to check if SSE is active
bool isSSEActive() {
    return useSSE;
}

// Login page HTML
void sendLoginPage(WiFiClient& client, String errorMsg) {
  String html = "<!DOCTYPE html><html><head><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">";
  html += "<meta charset=\"UTF-8\">";
  html += "<style>";
  html += "body { font-family: Arial; text-align: center; padding: 50px; }";
  html += ".login-box { max-width: 300px; margin: 0 auto; padding: 30px; border: 1px solid #ccc; border-radius: 10px; }";
  html += "input { width: 90%; padding: 12px; margin: 10px 0; border: 1px solid #ccc; border-radius: 5px; }";
  html += "button { background-color: #5B9BD5; color: white; padding: 12px 30px; border: none; border-radius: 5px; cursor: pointer; }";
  html += ".error { color: red; margin-bottom: 15px; }";
  html += "</style>";
  html += "</head><body>";
  html += "<div class=\"login-box\">";
  html += "<h2>Admin Login</h2>";
  if (errorMsg.length() > 0) {
    html += "<div class=\"error\">" + errorMsg + "</div>";
  }
  html += "<form method=\"POST\" action=\"/login\">";
  html += "<input type=\"text\" name=\"username\" placeholder=\"Username\" required><br>";
  html += "<input type=\"password\" name=\"password\" placeholder=\"Password\" required><br>";
  html += "<button type=\"submit\">Login</button>";
  html += "</form>";
  html += "</div>";
  html += "</body></html>";
  
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html");
  client.println("Connection: close");
  client.println();
  client.print(html);
}

// Main control panel (your existing html content)
void sendControlPanel(WiFiClient& client) {
  String htmlContent = "<!DOCTYPE html><html><head><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">";
  htmlContent += "<meta charset=\"UTF-8\">";
  htmlContent += "<style>";
  htmlContent += "body { font-family: Arial; text-align: center; padding: 20px; }";
  htmlContent += "button { background-color: #5B9BD5; color: white; padding: 12px 25px; font-size: 16px; margin: 5px; border: none; border-radius: 8px; cursor: pointer; }";
  htmlContent += "button:hover { background-color: #7BAED5; }";
  htmlContent += ".delete { background-color: #f44336; }";
  htmlContent += ".delete:hover { background-color: #d32f2f; }";
  htmlContent += ".add { background-color: #4CAF50; }";
  htmlContent += ".add:hover { background-color: #45a049; }";
  htmlContent += "input { padding: 10px; font-size: 16px; width: 80px; margin: 10px; }";
  htmlContent += ".log { background-color: #f0f0f0; border: 1px solid #ccc; border-radius: 8px; padding: 15px; margin-top: 20px; text-align: left; font-family: monospace; font-size: 12px; max-height: 300px; overflow-y: auto; white-space: pre-wrap; }";
  htmlContent += ".status { font-weight: bold; margin-top: 10px; padding: 10px; border-radius: 8px; }";
  htmlContent += ".green { background-color: #d4edda; color: #155724; }";
  htmlContent += ".red { background-color: #f8d7da; color: #721c24; }";
  htmlContent += ".blue { background-color: #d1ecf1; color: #0c5460; }";
  htmlContent += "</style>";
  
  htmlContent += "<script>";
  htmlContent += "let currentReader = null;";
  htmlContent += ""; // Trims and handles requests
  htmlContent += "async function send(cmd) {";
  htmlContent += "  clearLog();";
  htmlContent += "  if (currentReader) {";
  htmlContent += "    try { await currentReader.cancel(); } catch(e) {}";
  htmlContent += "  }";
  htmlContent += "  log('Sending command...', 'blue');";
  htmlContent += "  try {";
  htmlContent += "    const response = await fetch(cmd);";
  htmlContent += "    if (response.status === 401 || response.status === 302 || response.redirected) {";
  htmlContent += "      window.location.href = '/';";
  htmlContent += "      return;";
  htmlContent += "    }";
  htmlContent += "    const reader = response.body.getReader();";
  htmlContent += "    const decoder = new TextDecoder();";
  htmlContent += "    currentReader = reader;";
  htmlContent += "    let buffer = '';";
  htmlContent += "    while (true) {";
  htmlContent += "      const { value, done } = await reader.read();";
  htmlContent += "      if (done) break;";
  htmlContent += "      buffer += decoder.decode(value, { stream: true });";
  htmlContent += "      let lines = buffer.split('\\n');";
  htmlContent += "      buffer = lines.pop() || '';";
  htmlContent += "      for (const line of lines) {";
  htmlContent += "        const trimmed = line.trim();";
  htmlContent += "        if (trimmed.startsWith('{')) {";
  htmlContent += "          try {";
  htmlContent += "            const data = JSON.parse(trimmed);";
  htmlContent += "            log(data.message, data.status, data.data);";
  htmlContent += "          } catch(e) {}";
  htmlContent += "        }";
  htmlContent += "      }";
  htmlContent += "    }";
  htmlContent += "    if (buffer.trim().startsWith('{')) {";
  htmlContent += "      try {";
  htmlContent += "        const data = JSON.parse(buffer.trim());";
  htmlContent += "        log(data.message, data.status, data.data);";
  htmlContent += "      } catch(e) {}";
  htmlContent += "    }";
  htmlContent += "  } catch (error) {";
  htmlContent += "    if (error.name !== 'AbortError') {";
  htmlContent += "      log('Error: ' + error, 'red');";
  htmlContent += "      window.location.href = '/';";
  htmlContent += "    }";
  htmlContent += "  }";
  htmlContent += "  currentReader = null;";
  htmlContent += "}";
  htmlContent += "";
  htmlContent += "function addFinger() {";
  htmlContent += "  let id = document.getElementById('addId').value;";
  htmlContent += "  if(id >= 1 && id <= 127) send('/ADD,' + id);";
  htmlContent += "  else log('ID must be 1-127', 'red');";
  htmlContent += "}";
  htmlContent += "";
  htmlContent += "function deleteFinger() {";
  htmlContent += "  let id = document.getElementById('deleteId').value;";
  htmlContent += "  if(id >= 1 && id <= 127) send('/DELETE,' + id);";
  htmlContent += "  else log('ID must be 1-127', 'red');";
  htmlContent += "}";
  htmlContent += "";
  htmlContent += "function log(msg, type, data) {";
  htmlContent += "  let div = document.getElementById('log');";
  htmlContent += "  let time = new Date().toLocaleTimeString();";
  htmlContent += "  div.innerHTML += time + ' - ' + msg + '\\n';";
  htmlContent += "  if (data) {";
  htmlContent += "    div.innerHTML += '    ' + JSON.stringify(data, null, 2) + '\\n';";
  htmlContent += "  }";
  htmlContent += "  div.scrollTop = div.scrollHeight;";
  htmlContent += "  let statusDiv = document.getElementById('status');";
  htmlContent += "  statusDiv.innerHTML = msg;";
  htmlContent += "  statusDiv.className = 'status ' + type;";
  htmlContent += "}";
  htmlContent += "";
  htmlContent += "function clearLog() {";
  htmlContent += "  document.getElementById('log').innerHTML = '';";
  htmlContent += "  document.getElementById('status').innerHTML = 'Ready';";
  htmlContent += "  document.getElementById('status').className = 'status blue';";
  htmlContent += "}";
  htmlContent += "</script>";
  
  htmlContent += "</head><body>";
  
  htmlContent += "<h1>Fingerprint Access Control</h1>";
  
  htmlContent += "<button onclick=\"send('/SEARCH')\">Search</button>";
  htmlContent += "<button onclick=\"send('/LIST')\">List</button>";
  htmlContent += "<button onclick=\"send('/COUNT')\">Count</button>";
  htmlContent += "<button onclick=\"send('/HELP')\">Help</button>";
  htmlContent += "<button onclick=\"send('/DUMP_LOGS')\">Logs</button>";
  htmlContent += "<button onclick=\"send('/FAILED_LOGS')\">Failed Logins</button>";
  htmlContent += "<button onclick=\"window.location.href='/LOGOUT'\" style=\"background-color:#999\">Logout</button>";
  
  htmlContent += "<h2>Add Fingerprint</h2>";
  htmlContent += "ID: <input type=\"number\" id=\"addId\" min=\"1\" max=\"127\" value=\"1\">";
  htmlContent += "<button class=\"add\" onclick=\"addFinger()\">Add</button>";
  
  htmlContent += "<h2>Delete Fingerprint</h2>";
  htmlContent += "ID: <input type=\"number\" id=\"deleteId\" min=\"1\" max=\"127\" value=\"1\">";
  htmlContent += "<button class=\"delete\" onclick=\"deleteFinger()\">Delete</button>";
  
  htmlContent += "<h2>Status</h2>";
  htmlContent += "<div id=\"status\" class=\"status blue\">Ready</div>";
  
  htmlContent += "<h2>Messages</h2>";
  htmlContent += "<div id=\"log\" class=\"log\"></div>";
  
  htmlContent += "<button onclick=\"clearLog()\">Clear</button>";
  
  htmlContent += "</body></html>";
  
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html");
  client.println("Connection: close");
  client.println();
  client.print(htmlContent);
}