#include "Arduino_LED_Matrix.h"
#include <String.h>
#include <cstddef>
#include <Arduino.h>
#include "MatrixAlphabet.h"

ArduinoLEDMatrix matrix;
MatrixAlphabet *alphabet;

byte frame[8][12] = {
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }
};

void setup() {
  Serial.begin(115200);
  while (!Serial) { ; }
  matrix.begin();
  freemem();
  alphabet = new MatrixAlphabet;
  freemem();
}

void freemem() {
  static size_t z = 1 << 10;
  static size_t d = 1 << 10;
  void *x = malloc(z);
  if (x) {
    free(x);
    Serial.print("alloc: ");
    Serial.print(z, HEX);
    Serial.print(" (");
    Serial.print(z);
    Serial.print(") at: ");
    Serial.println(reinterpret_cast<uintptr_t>(x), HEX);
    z += d;
  } else {
    Serial.print("failed alloc:\t\t\t ");
    Serial.println(z, HEX);
    if (d > 16) {
      d >>= 1;
    }
    z -= d;
  }
}

int index = 0;

void loop() {
  freemem();
  for(int row = 0; row < 8; row++) {
    for(int col = 0; col < 12; col++) {
      frame[row][col] = 0;
    }
  }


  // index = index % 4;
  Letter letterA = alphabet->getLetterTest(index);
  // Serial.print("Rows:");
  // Serial.print(letterA.getRows());
  // Serial.print("\tCols:");
  // Serial.print(letterA.getCols());
  // Serial.println();
  for(int row = 0; row < letterA.getRows(); row++) {
    for(int col = 0; col < letterA.getCols(); col++) {
      frame[row][col] = letterA.getByteArray()[row][col];
      // Serial.print(letterA.getByteArray()[row][col]);
      // Serial.print(",");
    }
    // Serial.println();
  }
  
  // Serial.println("----------------");
  matrix.renderBitmap(frame, 8, 12);


  delay(100);
  index++;
}


