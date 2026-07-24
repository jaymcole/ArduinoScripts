#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <IRrecv.h>
#include <IRutils.h>
#include <ir_Mitsubishi.h>
#include "../secrets/secrets.h"

// --- Wi-Fi Settings (defined in secrets/secrets.h) ---
const char* ssid = SECRET_SSID;
const char* password = SECRET_PASSWORD;
const char* mdnsName = "mitsu-ir";            // Will be accessible at http://mitsu-ir.local

// --- Hardware Settings ---
const uint16_t kRecvPin = 44; // GPIO Pin for the IR Receiver on XIAO ESP32-S3
const uint16_t kCaptureBufferSize = 1024;
const uint8_t kTimeout = 15; 

// --- Instantiations ---
IRrecv irrecv(kRecvPin, kCaptureBufferSize, kTimeout, true);
decode_results results;
IRMitsubishiAC ac_decoder(0);
WebServer server(80);

// --- Global AC State Storage ---
// This struct holds the latest parameters so the web server can grab them at any time.
struct ACState {
  bool received = false;
  String rawHex = "None captured yet";
  bool power = false;
  float temp = 0.0;
  String mode = "Unknown";
  String fan = "Unknown";
  String vaneVert = "Unknown";
  String vaneHoriz = "Unknown";
} lastState;

// --- Helper to convert captured state to human-readable string ---
void updateGlobalACState() {
  lastState.received = true;

  // 1. Convert state to hex string
  lastState.rawHex = "";
  uint16_t state_length = results.bits / 8;
  for (uint16_t i = 0; i < state_length; i++) {
    char buf[3];
    sprintf(buf, "%02X", results.state[i]);
    lastState.rawHex += buf;
  }

  // 2. Load into the decoder
  ac_decoder.setRaw(results.state);

  // 3. Store the variables
  lastState.power = ac_decoder.getPower();
  lastState.temp = ac_decoder.getTemp();

  // Mode
  switch(ac_decoder.getMode()) {
    case kMitsubishiAcCool: lastState.mode = "COOL"; break;
    case kMitsubishiAcHeat: lastState.mode = "HEAT"; break;
    case kMitsubishiAcDry:  lastState.mode = "DRY"; break;
    case kMitsubishiAcAuto: lastState.mode = "AUTO"; break;
    case kMitsubishiAcFan:  lastState.mode = "FAN ONLY"; break;
    default: lastState.mode = "UNKNOWN";
  }

  // Fan
  uint8_t fan = ac_decoder.getFan();
  if (fan == kMitsubishiAcFanAuto) {
    lastState.fan = "AUTO";
  } else if (fan == kMitsubishiAcFanSilent) {
    lastState.fan = "SILENT";
  } else {
    lastState.fan = "SPEED " + String(fan);
  }

  // Vertical Vane
  uint8_t vane = ac_decoder.getVane();
  if (vane == kMitsubishiAcVaneAuto) {
    lastState.vaneVert = "AUTO";
  } else if (vane == kMitsubishiAcVaneSwing) {
    lastState.vaneVert = "SWING";
  } else {
    lastState.vaneVert = "POSITION " + String(vane);
  }

  // Horizontal Vane
  switch(ac_decoder.getWideVane()) {
    case kMitsubishiAcWideVaneAuto:  lastState.vaneHoriz = "AUTO"; break;
    case kMitsubishiAcWideVaneWide:  lastState.vaneHoriz = "WIDE / SWING"; break;
    case kMitsubishiAcWideVaneLeft:  lastState.vaneHoriz = "LEFT"; break;
    case kMitsubishiAcWideVaneRight: lastState.vaneHoriz = "RIGHT"; break;
    case kMitsubishiAcWideVaneMiddle:lastState.vaneHoriz = "MIDDLE"; break;
    default: lastState.vaneHoriz = "POSITION " + String(ac_decoder.getWideVane());
  }
}

// --- Web Server HTML Generator ---
void handleRoot() {
  String html = "<!DOCTYPE html><html><head><meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">";
  html += "<title>Mitsubishi IR Monitor</title>";
  html += "<style>";
  html += "body { font-family: -apple-system, sans-serif; background: #f4f4f9; color: #333; text-align: center; padding: 20px; }";
  html += ".card { background: white; max-width: 450px; margin: 40px auto; padding: 30px; border-radius: 12px; box-shadow: 0 4px 15px rgba(0,0,0,0.1); }";
  html += "h1 { color: #0066cc; font-size: 24px; margin-bottom: 20px; }";
  html += ".state-row { display: flex; justify-content: space-between; padding: 10px 0; border-bottom: 1px solid #eee; font-size: 16px; }";
  html += ".state-row:last-child { border-bottom: none; }";
  html += ".label { font-weight: bold; color: #666; }";
  html += ".value { color: #111; }";
  html += ".power-on { color: #2ecc71; font-weight: bold; }";
  html += ".power-off { color: #e74c3c; font-weight: bold; }";
  html += ".raw-box { background: #222; color: #00ff00; font-family: monospace; padding: 10px; border-radius: 6px; font-size: 11px; word-break: break-all; margin-top: 15px; }";
  html += "</style>";
  // Auto-refresh the page every 3 seconds to pull the latest captured data
  html += "<script>setInterval(() => { location.reload(); }, 3000);</script>"; 
  html += "</head><body>";
  
  html += "<div class=\"card\">";
  html += "<h1>Mitsubishi AC Status</h1>";
  
  if (!lastState.received) {
    html += "<p style='color: #888;'>Waiting to capture an IR command...</p>";
  } else {
    html += "<div class=\"state-row\"><span class=\"label\">Power:</span>";
    if (lastState.power) {
      html += "<span class=\"value power-on\">ON</span></div>";
    } else {
      html += "<span class=\"value power-off\">OFF</span></div>";
    }
    
    html += "<div class=\"state-row\"><span class=\"label\">Target Temp:</span><span class=\"value\">" + String(lastState.temp, 1) + " &deg;C</span></div>";
    html += "<div class=\"state-row\"><span class=\"label\">Mode:</span><span class=\"value\">" + lastState.mode + "</span></div>";
    html += "<div class=\"state-row\"><span class=\"label\">Fan Speed:</span><span class=\"value\">" + lastState.fan + "</span></div>";
    html += "<div class=\"state-row\"><span class=\"label\">Vane (Vertical):</span><span class=\"value\">" + lastState.vaneVert + "</span></div>";
    html += "<div class=\"state-row\"><span class=\"label\">Vane (Horizontal):</span><span class=\"value\">" + lastState.vaneHoriz + "</span></div>";
    
    html += "<div style='margin-top: 20px; font-weight: bold; color: #666; font-size: 12px; text-align: left;'>Last Hex Code:</div>";
    html += "<div class=\"raw-box\">0x" + lastState.rawHex + "</div>";
  }
  
  html += "</div></body></html>";
  server.send(200, "text/html", html);
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // 1. Connect to local Wi-Fi
  Serial.print("Connecting to Wi-Fi");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWi-Fi Connected!");
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());

  // 2. Start mDNS (.local responder)
  if (MDNS.begin(mdnsName)) {
    Serial.printf("mDNS responder started. Access at: http://%s.local\n", mdnsName);
  } else {
    Serial.println("Error setting up MDNS responder!");
  }

  // 3. Configure HTTP routing
  server.on("/", handleRoot);
  server.begin();
  Serial.println("HTTP Server started.");

  // 4. Fire up the IR Receiver
  irrecv.enableIRIn();
  Serial.printf("IR receiver listening on GPIO %d\n", kRecvPin);
}

void loop() {
  // Keep the web server running and listening for requests
  server.handleClient();

  // Check if an IR code was captured
  if (irrecv.decode(&results)) {
    if (results.decode_type == decode_type_t::MITSUBISHI_AC) {
      Serial.println("Captured Mitsubishi AC command! Updating web interface...");
      updateGlobalACState();
    } else {
      Serial.printf("Received unrelated IR protocol: %s\n", typeToString(results.decode_type).c_str());
    }
    irrecv.resume(); // Resume receiver
  }
  
  delay(1); // Small safety yield to prevent watchdog resets
}