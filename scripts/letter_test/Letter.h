#ifndef LETTER_H
#define LETTER_H

#include <iostream>
#include <vector>
#include <stdexcept>
#include <array> 

class Letter {
    public:
      Letter(int rows, int cols);
      Letter(int rows, int cols, const std::vector<std::vector<uint8_t>> byteArray);
      void fillFromByteArray(const std::vector<std::vector<uint8_t>> byteArray);
      std::vector<std::vector<uint8_t>> getByteArray();
      int getRows();
      int getCols();

    private:
      int rows ;
      int cols;
      std::vector<std::vector<uint8_t>> letterArray;
};

#endif