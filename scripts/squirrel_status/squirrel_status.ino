#include "WiFiS3.h"
#include "Arduino_LED_Matrix.h"
#include "../secrets/secrets.h"

// --- WiFi Credentials (defined in secrets/secrets.h) ---
const char* ssid     = SECRET_SSID;
const char* password = SECRET_PASSWORD;


WiFiServer server(80);
ArduinoLEDMatrix matrix;

// --- State Management ---
enum State { STATE_NONE, STATE_BIRD, STATE_SQUIRREL };
State currentState = STATE_NONE;

unsigned long stateStartTime = 0;
const unsigned long DISPLAY_DURATION = 30000; // 30 seconds

// --- Visually Mapped Animation Frames (8 Rows x 12 Columns) ---

// BIRD ANIMATION (Dynamic Side Profile)
const byte bird_frame_1[8][12] = {
  {0,0,0,0,0,0,0,0,0,0,0,0},
  {0,0,1,1,0,0,0,0,0,1,1,0}, 
  {0,0,0,1,1,1,1,1,1,1,1,0}, 
  {0,0,0,0,1,1,1,1,1,1,1,1}, 
  {0,0,0,0,0,1,1,1,1,1,1,0}, 
  {0,0,0,0,0,0,1,1,1,1,0,0}, 
  {0,0,0,0,0,0,0,0,0,0,0,0},
  {0,0,0,0,0,0,0,0,0,0,0,0}
};

const byte bird_frame_2[8][12] = {
  {0,0,0,0,0,0,0,0,0,0,0,0},
  {0,0,0,0,0,0,0,0,0,0,0,0}, 
  {0,0,0,0,1,1,1,1,1,1,0,0}, 
  {0,0,0,1,1,1,1,1,1,1,1,0}, 
  {0,0,1,1,1,1,1,1,1,1,1,1}, 
  {0,0,0,1,1,1,1,1,1,1,1,0}, 
  {0,0,0,0,0,0,1,1,0,0,0,0}, 
  {0,0,0,0,0,0,0,0,0,0,0,0}
};

// SQUIRREL ANIMATION (Highly Defined Bushy Tail)
const byte squirrel_frame_1[8][12] = {
  {0,0,1,1,1,0,0,0,0,0,0,0}, 
  {0,1,1,0,0,0,0,1,0,0,0,0}, 
  {1,1,0,0,1,1,1,1,1,0,0,0}, 
  {1,1,0,1,1,1,1,1,1,1,0,0}, 
  {1,1,1,1,1,1,1,1,0,0,0,0}, 
  {0,1,1,1,1,1,1,0,0,0,0,0}, 
  {0,0,0,1,0,0,1,0,0,0,0,0}, 
  {0,0,0,0,0,0,0,0,0,0,0,0}
};

const byte squirrel_frame_2[8][12] = {
  {0,0,0,0,0,0,0,0,0,0,0,0},
  {0,1,1,1,1,0,0,1,0,0,0,0}, 
  {0,1,1,1,1,1,1,1,1,0,0,0}, 
  {0,0,0,1,1,1,1,1,1,1,0,0}, 
  {0,0,1,1,1,1,1,1,1,0,0,0}, 
  {0,1,1,1,1,1,1,1,0,0,0,0}, 
  {0,0,0,1,1,0,0,1,1,0,0,0}, 
  {0,0,0,0,0,0,0,0,0,0,0,0}
};

// Animation timing variables
unsigned long lastFrameChange = 0;
int currentFrame = 0;
const unsigned long FRAME_DELAY = 200; // Animation speed (ms)

void setup() {
  Serial.begin(115200);
  matrix.begin();

  // Set the local hostname before connecting to network
  WiFi.setHostname("matrix-iot");

  Serial.print("Connecting to Wi-Fi...");
  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  // IP Assignment Guard
  while (WiFi.localIP().toString() == "0.0.0.0") {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\nConnected successfully!");
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());
  Serial.println("Accessible at: http://matrix-iot.local/");

  server.begin();
}

void loop() {
  handleWebRequests();
  handleTimeout();
  renderLEDMatrix();
}

void handleWebRequests() {
  WiFiClient client = server.available();
  if (!client) return;

  String currentLine = "";
  while (client.connected()) {
    if (client.available()) {
      char c = client.read();
      if (c == '\n') {
        if (currentLine.length() == 0) {
          // End of headers, send 200 OK
          client.println("HTTP/1.1 200 OK");
          client.println("Content-type:text/plain");
          client.println("Connection: close");
          client.println();
          client.println("Status acknowledged.");
          break;
        } else {
          // Handle incoming route commands
          if (currentLine.startsWith("GET /bird")) {
            currentState = STATE_BIRD;
            stateStartTime = millis(); 
            Serial.println("Command: BIRD (Timer reset)");
          } else if (currentLine.startsWith("GET /squirrel")) {
            currentState = STATE_SQUIRREL;
            stateStartTime = millis(); 
            Serial.println("Command: SQUIRREL (Timer reset)");
          } else if (currentLine.startsWith("GET /clear")) {
            currentState = STATE_NONE;
            Serial.println("Command: CLEAR");
          }
          currentLine = "";
        }
      } else if (c != '\r') {
        currentLine += c;
      }
    }
  }
  client.stop();
}

void handleTimeout() {
  if (currentState != STATE_NONE) {
    if (millis() - stateStartTime >= DISPLAY_DURATION) {
      currentState = STATE_NONE;
      Serial.println("Timeout reached. Reverting to empty screen.");
    }
  }
}

void renderLEDMatrix() {
  if (millis() - lastFrameChange >= FRAME_DELAY) {
    currentFrame = (currentFrame == 0) ? 1 : 0;
    lastFrameChange = millis();
  }

  switch (currentState) {
    case STATE_BIRD:
      if (currentFrame == 0) matrix.renderBitmap(bird_frame_1, 8, 12);
      else matrix.renderBitmap(bird_frame_2, 8, 12);
      break;

    case STATE_SQUIRREL:
      if (currentFrame == 0) matrix.renderBitmap(squirrel_frame_1, 8, 12);
      else matrix.renderBitmap(squirrel_frame_2, 8, 12);
      break;

    case STATE_NONE:
    default:
      matrix.clear();
      break;
  }
}