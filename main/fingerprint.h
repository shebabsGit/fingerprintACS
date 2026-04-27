#ifndef FINGERPRINT_H
#define FINGERPRINT_H

#include <Arduino.h>
#include <Adafruit_Fingerprint.h>
#include <WiFiS3.h>

// External reference to the fingerprint sensor object from main.ino
extern Adafruit_Fingerprint finger;

//External to time timesync
extern bool timeSynced;

// Client management functions
void setCurrentClient(WiFiClient* client);
WiFiClient* getCurrentClient();

// API command processing
void handleFingerprintCommand(String command);

// Core operations
void fingerprint_add(int id);
void fingerprint_delete(int id);
void fingerprint_search();
void fingerprint_list_all();
void fingerprint_get_count();

// Ultrasonic functions
int readUltrasonicDistance();
void checkUltrasonicAndLog();
void logToEEPROM(int userID, String event);

// Helper functions
void sendJSONResponse(String status, String message, String data = "");
uint8_t enrollFingerprint(uint8_t id);

void dumpLogs();

// Failed login logging
void logFailedLogin(String username, String clientIP);
void dumpFailedLogs();

// Time functions
unsigned long getCurrentTimestamp();
void syncRTCWithNTP();

#endif