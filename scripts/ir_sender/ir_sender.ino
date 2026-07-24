/*
 * ESP32-S3 Web Server to Control Mitsubishi AC via IR
 * Targets: Seeed Studio ESP32-S3 (pin 7) and Mitsubishi SG15H / MSZ-FH09NA
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <IRremoteESP8266.h>
#include <ir_Mitsubishi.h>
#include "../secrets/secrets.h"

// --- WIFI CONFIGURATION (defined in secrets/secrets.h) ---
const char* ssid = SECRET_SSID;
const char* password = SECRET_PASSWORD;

// --- IR SENDER CONFIGURATION ---
// GPIO 7 on Seeed ESP32-S3 is labeled physically as "D8"
const uint16_t kIrLedPin = 7; 

// Create the dedicated Mitsubishi AC controller object
IRMitsubishiAC ac(kIrLedPin); 

// Start WebServer on port 80
WebServer server(80);

void handleRoot() {
  String html = "<!DOCTYPE html><html><head>";
  html += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">";
  html += "<style>body{font-family:sans-serif; text-align:center; padding:20px; background:#f4f4f9;}";
  html += ".btn{display:inline-block; padding:15px 25px; margin:10px; font-size:18px; color:white; background:#0066cc; border:none; border-radius:5px; text-decoration:none;}";
  html += ".btn-off{background:#cc0000;} .temp-box{font-size:24px; margin:20px 0;}</style>";
  html += "</head><body>";
  html += "<h1>Mitsubishi AC Controller</h1>";
  html += "<div class='temp-box'>Current Target: " + String(ac.getTemp()) + "&deg;C</div>";
  html += "<p>Quick Controls:</p>";
  html += "<a href=\"/set?temp=21\" class=\"btn\">Set to 21&deg;C (70&deg;F)</a>";
  html += "<a href=\"/set?temp=24\" class=\"btn\">Set to 24&deg;C (75&deg;F)</a><br>";
  html += "<a href=\"/off\" class=\"btn btn-off\">Turn AC OFF</a>";
  html += "</body></html>";
  
  server.send(200, "text/html", html);
}

void handleSetTemp() {
  if (server.hasArg("temp")) {
    String tempStr = server.arg("temp");
    float targetTemp = tempStr.toFloat();
    
    // Mitsubishi AC range validation (usually 16 to 31 Celsius)
    if (targetTemp >= 16.0 && targetTemp <= 31.0) {
      
      // Configure the AC State
      ac.on();                     // Ensure the power state is set to ON
      ac.setMode(kMitsubishiAcCool); // Force cool mode (change to kMitsubishiAcHeat if desired)
      ac.setTemp(targetTemp);      // Set requested temperature
      ac.setFan(kMitsubishiAcFanAuto); // Keep fan on Auto
      
      // Transmit the complete packet
      ac.send(); 
      
      String response = "AC turned ON and set to " + String(targetTemp) + " C";
      Serial.println(response);
      server.send(200, "text/plain", response);
    } else {
      server.send(400, "text/plain", "Error: Temperature must be between 16 and 31 Celsius.");
    }
  } else {
    server.send(400, "text/plain", "Missing 'temp' parameter. Usage: /set?temp=22");
  }
}

void handleACOff() {
  ac.off(); // Set state to off
  ac.send(); // Transmit off command
  
  Serial.println("AC Power Off signal sent.");
  server.send(200, "text/plain", "AC turned OFF.");
}

void setup() {
  Serial.begin(115200);
  // Wait briefly for a USB serial host, but DON'T block forever.
  // On the ESP32-S3's native USB, Serial stays false when powered from a
  // wall adapter (no USB host), which would otherwise hang setup() here.
  for (uint8_t i = 0; i < 20 && !Serial; i++) {
    delay(50); // up to ~1s, then continue with or without a host
  }

  // Initialize the IR sender
  ac.begin();

  // Connect to WiFi
  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected.");
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());

  // Setup mDNS responder (allows http://mitsubishi.local/ in browser)
  if (MDNS.begin("mitsubishi")) {
    Serial.println("mDNS responder started: http://accontroller.local/basement");
  } else {
    Serial.println("Error setting up MDNS responder!");
  }

  // Register endpoints
  server.on("/", handleRoot);
  server.on("/set", handleSetTemp);
  server.on("/off", handleACOff);

  server.begin();
  Serial.println("HTTP server started.");
}

void loop() {
  server.handleClient();
  delay(2); // yield to keep ESP32 WiFi stack happy
}