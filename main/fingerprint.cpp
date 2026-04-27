#include "fingerprint.h"
#include <EEPROM.h>
#include <RTC.h>

// Forward declarations for functions from main.ino
extern bool isSSEActive();

int lastDistance = 0;
bool personInDoorway = false;
bool fingerprintAuthorized = false;
int lastAuthorizedUser = -1;
bool personInside = false;
int currentUserInside = -1;

// Failed login log structure
#define MAX_FAILED_LOGS 20


// ===== ENTRY FOR FAILED LOGIN =====
struct FailedLogEntry {
    unsigned long timestamp;
    char username[20];
    char clientIP[16];  // IPv4 address max length is 15 + null terminator
};

// Failed log storage
FailedLogEntry failedLogs[MAX_FAILED_LOGS];
int failedLogCount = 0;


// ===== FINGERPRINT =====
void handleFingerprintCommand(String command) {
    command.trim();
    command.toUpperCase();  // Convert to uppercase for case-insensitive matching
    
	// SILENTLY IGNORE EVENTS - no Serial print, no response
    if (command == "events") {
        return;  // Exit immediately, nothing printed to Serial
    }
	
    if (command.startsWith("ADD")) {
        // Format: ADD,<id>
        int commaIndex = command.indexOf(',');
        if (commaIndex > 0) {
            int id = command.substring(commaIndex + 1).toInt();
            fingerprint_add(id);
        } else {
            sendJSONResponse("error", "Usage: ADD,<id> (id 1-127)", "");
        }
    }
    else if (command.startsWith("DELETE")) {
        // Format: DELETE,<id>
        int commaIndex = command.indexOf(',');
        if (commaIndex > 0) {
            int id = command.substring(commaIndex + 1).toInt();
            fingerprint_delete(id);
        } else {
            sendJSONResponse("error", "Usage: DELETE,<id> (id 1-127)", "");
        }
    }
    else if (command == "SEARCH") {
        fingerprint_search();
    }
    else if (command == "LIST") {
        fingerprint_list_all();
    }
    else if (command == "COUNT") {
        fingerprint_get_count();
    }
    else if (command == "HELP") {
        String commands = "{";
        commands += "\"commands\":[";
        commands += "\"ADD,<id>\",";
        commands += "\"DELETE,<id>\",";
        commands += "\"SEARCH\",";
        commands += "\"LIST\",";
        commands += "\"COUNT\",";
        commands += "\"DUMP_LOGS\",";
        commands += "\"HELP\"";
        commands += "],";
        commands += "\"description\":\"Send commands via HTTP GET requests\"";
        commands += "}";
        sendJSONResponse("info", "Available commands", commands);
    }
    else if (command == "DUMP_LOGS") {
        dumpLogs();
    }
    else if (command == "FAILED_LOGS") {
        dumpFailedLogs();
    }
    else if (command.length() > 0) {
        sendJSONResponse("error", "Unknown command. Type HELP", "");
    }
}

void fingerprint_add(int id) {
    // Validate ID range
    delay(500);
    if (id < 1 || id > 127) {
        sendJSONResponse("error", "ID must be between 1-127", "");
        return;
    }
    
    // Check if sensor is responding
    if (!finger.verifyPassword()) {
        sendJSONResponse("error", "Sensor not responding", "");
        return;
    }
    
    // Check if ID already exists
    if (finger.loadModel(id) == FINGERPRINT_OK) {
        sendJSONResponse("error", "ID already exists", "{\"id\":" + String(id) + "}");
        return;
    }
    
    enrollFingerprint(id);
}

uint8_t enrollFingerprint(uint8_t id) {
    int p = -1;
    
    // First scan - wait for finger
    sendJSONResponse("info", "Place your finger on the sensor...", "");
    
    for (int attempts = 0; attempts < 30; attempts++) {
        p = finger.getImage();
        if (p == FINGERPRINT_OK) break;
        if (p == FINGERPRINT_NOFINGER) {
            if (attempts % 5 == 0) {
                sendJSONResponse("info", "Waiting for finger...", "");
            }
            delay(500);
            continue;
        }
        delay(500);
    }
    
    if (p != FINGERPRINT_OK) return p;
    
    sendJSONResponse("success", "Image captured", "");
    
    // Convert first image
    p = finger.image2Tz(1);
    if (p != FINGERPRINT_OK) return p;
    
    sendJSONResponse("success", "First scan complete.", "");
    delay(200);
    
    // Wait for finger removal
    sendJSONResponse("info", "Remove your finger", "");
    while (finger.getImage() != FINGERPRINT_NOFINGER) {
        delay(100);
    }
    
    delay(500);
    sendJSONResponse("info", "Place the SAME finger again", "");
    
    // Second scan
    for (int attempts = 0; attempts < 30; attempts++) {
        p = finger.getImage();
        if (p == FINGERPRINT_OK) break;
        if (p == FINGERPRINT_NOFINGER) {
            delay(500);
            continue;
        }
        delay(500);
    }
    
    if (p != FINGERPRINT_OK) return p;
    
    sendJSONResponse("success", "Second image captured", "");
    
    // Convert second image
    p = finger.image2Tz(2);
    if (p != FINGERPRINT_OK) return p;
    
    // Create model
    p = finger.createModel();
    if (p == FINGERPRINT_ENROLLMISMATCH) {
        return FINGERPRINT_ENROLLMISMATCH;
    }
    if (p != FINGERPRINT_OK) return p;
    
    delay(200);
    sendJSONResponse("info", "Creating fingerprint model...", "");
    
    // Store model
    p = finger.storeModel(id);

    delay(200);
    if (p == FINGERPRINT_OK) {
        sendJSONResponse("success", "Fingerprint ID " + String(id) + " added successfully", "");
    }
    else {
        sendJSONResponse("error", "Failed to store fingerprint", "");
    }

    return p;
}

void fingerprint_delete(int id) {
    if (id < 1 || id > 127) {
        sendJSONResponse("error", "ID must be between 1-127", "");
        return;
    }
    
    int result = finger.deleteModel(id);
    
    switch (result) {
        case FINGERPRINT_OK:
            sendJSONResponse("success", "Fingerprint ID " + String(id) + " deleted", "");
            break;
        case FINGERPRINT_BADLOCATION:
            sendJSONResponse("error", "No fingerprint found at ID " + String(id), "");
            break;
        case FINGERPRINT_FLASHERR:
            sendJSONResponse("error", "Flash memory error", "");
            break;
        default:
            sendJSONResponse("error", "Failed to delete fingerprint", "");
            break;
    }
}

void fingerprint_search() {
    delay(500);
    sendJSONResponse("info", "Place finger on sensor to search", "");
    
    // Get image
    int p = -1;
    for (int attempts = 0; attempts < 30; attempts++) {
        p = finger.getImage();
        if (p == FINGERPRINT_OK) break;
        if (p == FINGERPRINT_NOFINGER) {
            if (attempts % 5 == 0) {
                sendJSONResponse("info", "Waiting for finger...", "");
            }
            delay(500);
            continue;
        }
        delay(500);
    }
    
    if (p != FINGERPRINT_OK) {
        sendJSONResponse("error", "Failed to get fingerprint image", "");
        return;
    }
    
    sendJSONResponse("success", "Image captured", "");
    
    // Convert image
    p = finger.image2Tz();
    if (p != FINGERPRINT_OK) {
        sendJSONResponse("error", "Failed to convert image", "");
        return;
    }
    
    // Search database
    p = finger.fingerSearch();
    if (p == FINGERPRINT_OK) {
        fingerprintAuthorized = true;
        lastAuthorizedUser = finger.fingerID;
        sendJSONResponse("info", "Verified - please walk through the door", "");

        String data = "{";
        data += "\"id\":" + String(finger.fingerID) + ",";
        data += "\"confidence\":" + String(finger.confidence);
        data += "}";
    } else {
        sendJSONResponse("error", "Fingerprint not found in database", "");
    }
}

void fingerprint_list_all() {
    finger.getTemplateCount();
    
    if (finger.templateCount == 0) {
        sendJSONResponse("info", "No fingerprints stored", "{\"count\":0,\"ids\":[]}");
        return;
    }
    
    String data = "{";
    data += "\"count\":" + String(finger.templateCount) + ",";
    data += "\"ids\":[";
    
    bool first = true;
    for (int id = 1; id <= 127; id++) {
        if (finger.loadModel(id) == FINGERPRINT_OK) {
            if (!first) {
                data += ",";
            }
            data += String(id);
            first = false;
        }
    }
    data += "]}";
    
    sendJSONResponse("success", "Fingerprint list retrieved", data);
}

void fingerprint_get_count() {
    finger.getTemplateCount();
    String data = "{\"count\":" + String(finger.templateCount) + "}";
    sendJSONResponse("success", "Template count retrieved", data);
}


// ===== JSON =====
void sendJSONResponse(String status, String message, String data) {
    String response = "{";
    response += "\"status\":\"" + status + "\",";
    response += "\"message\":\"" + message + "\"";
    
    if (data.length() > 0) {
        response += ",\"data\":" + data;
    }
    
    response += ",\"timestamp\":" + String(millis());
    response += "}\n";
    
    Serial.println(response);
    
    WiFiClient* client = getCurrentClient();
    if (client != nullptr && client->connected()) {
        client->print(response);
        client->flush();
    }
}


// ===== ULTRASONIC SENSOR =====
void checkUltrasonicAndLog() {
    int distance = readUltrasonicDistance();
    
    if (distance < 0 || distance > 200) return;
    
    // Person just entered the doorway (50cm → 5cm transition)
    if (distance < 15 && lastDistance > 40 && !personInDoorway) {
        personInDoorway = true;
        
        // If fingerprint was just verified, this is an ENTRY
        if (fingerprintAuthorized) {
            logToEEPROM(lastAuthorizedUser, "ENTRY");
            sendJSONResponse("access_log", "ENTRY logged", "{\"user_id\":" + String(lastAuthorizedUser) + "}");
            fingerprintAuthorized = false;
            personInside = true;  // Track that someone is inside
            currentUserInside = lastAuthorizedUser;
        }
        // If someone is already inside and no recent auth, this could be an EXIT
        else if (personInside) {
            logToEEPROM(currentUserInside, "EXIT");
            sendJSONResponse("access_log", "EXIT logged", "{\"user_id\":" + String(currentUserInside) + "}");
            personInside = false;
            currentUserInside = -1;
        }
    }
    
    // Person has left the doorway (5cm → 50cm transition)
    if (distance > 40 && lastDistance < 15 && personInDoorway) {
        personInDoorway = false;
    }
    
    lastDistance = distance;
}

int readUltrasonicDistance() {
    // You'll need to define these pins in main.ino and make them accessible
    // For now, using hardcoded pins - you can adjust
    const int echoPin = 5;
    const int trigPin = 6;
    
    digitalWrite(trigPin, LOW);
    delayMicroseconds(2);
    digitalWrite(trigPin, HIGH);
    delayMicroseconds(10);
    digitalWrite(trigPin, LOW);
    
    long duration = pulseIn(echoPin, HIGH, 30000);  // Timeout after 30ms
    
    if (duration == 0) return -1;  // No echo received
    
    int distance = duration * 0.034 / 2;
    return distance;
}



// ===== LOGS =====
void logToEEPROM(int userID, String event) {
    // Simple struct for log entry
    struct LogEntry {
        unsigned long timestamp;
        int userID;
        char eventType[10];  // "ENTRY" or "EXIT"
    };
    
    // Read current log count from EEPROM address 0
    int logCount = 0;
    EEPROM.get(0, logCount);
    
    // Calculate address for this entry (start at address 4 to leave room for count)
    int addr = 4 + (logCount * sizeof(LogEntry));
    
    // Create and write the log entry
    LogEntry entry;
    entry.timestamp = getCurrentTimestamp();
    entry.userID = userID;
    event.toCharArray(entry.eventType, 10);
    
    EEPROM.put(addr, entry);
    
    // Increment and save log count (wrap around at 20 entries to prevent overflow)
    logCount++;
    if (logCount > 20) logCount = 0;  // Circular buffer
    EEPROM.put(0, logCount);
    
}

void dumpLogs() {
    struct LogEntry {
        unsigned long timestamp;
        int userID;
        char eventType[10];
    };
    
    int logCount = 0;
    EEPROM.get(0, logCount);
    
    if (logCount == 0) {
        sendJSONResponse("info", "No logs found", "");
        return;
    }
    
    String logs = "[";
    for (int i = 0; i < logCount && i < 20; i++) {
        LogEntry entry;
        int addr = 4 + (i * sizeof(LogEntry));
        EEPROM.get(addr, entry);
        
        // Convert Unix timestamp to readable time string
        RTCTime logTime = RTCTime(entry.timestamp);
        char timeStr[20];
        snprintf(timeStr, sizeof(timeStr), "%02d:%02d:%02d %02d/%02d/%04d",
                 logTime.getHour() +1,
                 logTime.getMinutes(),
                 logTime.getSeconds(),
                 logTime.getDayOfMonth(),
                 logTime.getMonth(),
                 logTime.getYear());
        
        if (i > 0) logs += ",";
        logs += "{";
        logs += "\"time\":\"" + String(timeStr) + "\",";
        logs += "\"user_id\":" + String(entry.userID) + ",";
        logs += "\"event\":\"" + String(entry.eventType) + "\"";
        logs += "}";
    }
    logs += "]";
    
    sendJSONResponse("success", "Logs retrieved", logs);
}

void logFailedLogin(String username, String clientIP) {
    // Get current timestamp
    unsigned long now = getCurrentTimestamp();

    // Load existing failed logs from EEPROM
    EEPROM.get(300, failedLogCount);

    if (failedLogCount > MAX_FAILED_LOGS) {
        failedLogCount = 0;
    }

    // Load existing logs if any
    if (failedLogCount > 0) {
        EEPROM.get(304, failedLogs);
    }

    // Add new log at the current index
    failedLogs[failedLogCount].timestamp = now;
    username.toCharArray(failedLogs[failedLogCount].username, 20);
    clientIP.toCharArray(failedLogs[failedLogCount].clientIP, 16);

    // Write back to EEPROM
    EEPROM.put(304, failedLogs);

    // Increment and store count
    failedLogCount++;
    if (failedLogCount >= MAX_FAILED_LOGS) {
        failedLogCount = 0;
    }
    EEPROM.put(300, failedLogCount);

    // Print to Serial for visibility
    Serial.println("=== FAILED LOGIN ATTEMPT ===");
    RTCTime currentTime;
    RTC.getTime(currentTime);
    Serial.println("Time: " + String(currentTime));
    Serial.println("Username: " + username);
    Serial.println("Client IP: " + clientIP);
    Serial.println("=============================");
}

void dumpFailedLogs() {
    // Load failed logs from EEPROM
    EEPROM.get(300, failedLogCount);
    EEPROM.get(304, failedLogs);
    
    if (failedLogCount == 0) {
        sendJSONResponse("info", "No failed login attempts recorded", "");
        return;
    }
    
    String logs = "[";
    int count = 0;
    for (int i = 0; i < MAX_FAILED_LOGS && count < failedLogCount; i++) {
        if (failedLogs[i].timestamp == 0) continue;
        
        // Convert timestamp to readable time
        RTCTime logTime = RTCTime(failedLogs[i].timestamp);
        int displayHour = logTime.getHour() + 1;
        if (displayHour > 23) displayHour = 0;
        
        char timeStr[25];
        snprintf(timeStr, sizeof(timeStr), "%02d:%02d:%02d %02d/%02d/%04d",
                 displayHour,
                 logTime.getMinutes(),
                 logTime.getSeconds(),
                 logTime.getDayOfMonth(),
                 logTime.getMonth(),
                 logTime.getYear());
        
        if (count > 0) logs += ",";
        logs += "{";
        logs += "\"time\":\"" + String(timeStr) + "\",";
        logs += "\"username\":\"" + String(failedLogs[i].username) + "\",";
        logs += "\"ip\":\"" + String(failedLogs[i].clientIP) + "\"";
        logs += "}";
        count++;
    }
    logs += "]";
    
    sendJSONResponse("failed_logs", "Failed login attempts", logs);
}