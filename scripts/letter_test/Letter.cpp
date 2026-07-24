#include "Letter.h"

Letter::Letter(int rows_, int columns_) {
  rows = rows_;
  cols = columns_; 
  letterArray = std::vector<std::vector<uint8_t>>(rows, std::vector<uint8_t>(cols, 0));
}

Letter::Letter(int rows_, int columns_, const std::vector<std::vector<uint8_t>> byteArray) {
  rows = rows_;
  cols = columns_; 
  letterArray = byteArray;
}

void Letter::fillFromByteArray(const std::vector<std::vector<uint8_t>> byteArray) {
  for (size_t i = 0; i < rows; ++i) {
      for (size_t j = 0; j < cols; ++j) {
          letterArray[i][j] = byteArray[i][j];
      }
  }
}

std::vector<std::vector<uint8_t>> Letter::getByteArray() {
  return letterArray;
}

int Letter::getRows() {
  return rows;
}

int Letter::getCols() {
  return cols;
}