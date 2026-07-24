#ifndef MATRIX_ALPHABET_H
#define MATRIX_ALPHABET_H

#include <iostream>
#include <vector>
#include <stdexcept>
#include <array> 
#include "Letter.h"

class MatrixAlphabet {
public:
    MatrixAlphabet();
    Letter getLetterTest(int index);

private:
    Letter A;
    Letter B;
    Letter C;
    Letter D;
    Letter E;
    Letter F;
    Letter G;
    Letter H;
    Letter I;
    Letter J;
    Letter K;
    Letter L;
    Letter M;
    Letter N;
    Letter O;
    Letter P;
    Letter Q;
    Letter R;
    Letter S;
    Letter T;
    Letter U;
    Letter V;
    Letter W;
    Letter X;
    Letter Y;
    Letter Z;
    std::vector<Letter> letters;
};

#endif