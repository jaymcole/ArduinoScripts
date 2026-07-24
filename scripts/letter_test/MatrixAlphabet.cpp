#include "MatrixAlphabet.h"

MatrixAlphabet::MatrixAlphabet() : 
  A(5, 3),
  B(5, 3),
  C(5, 3),
  D(5, 3),
  E(5, 3),
  F(5, 3),
  G(5, 3),
  H(5, 3),
  I(5, 3),
  J(5, 3),
  K(5, 3),
  L(5, 3),
  M(5, 3),
  N(5, 3),
  O(5, 3),
  P(5, 3),
  Q(5, 3),
  R(5, 3),
  S(5, 3),
  T(5, 3),
  U(5, 3),
  V(5, 3),
  W(5, 3),
  X(5, 3),
  Y(5, 3),
  Z(5, 3)
 {
  
  A.fillFromByteArray({
    { 0, 1, 0 },
    { 1, 0, 1 },
    { 1, 1, 1 },
    { 1, 0, 1 },
    { 1, 0, 1 }
  });

  B.fillFromByteArray({
    { 1, 1, 0},
    { 1, 0, 1},
    { 1, 1, 0},
    { 1, 0, 1},
    { 1, 1, 0}
  });

  C.fillFromByteArray({
    { 0, 1, 0},
    { 1, 0, 1},
    { 1, 0, 0},
    { 1, 0, 1},
    { 0, 1, 0}
  });

  D.fillFromByteArray({
    { 1, 1, 0},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 0}
  });

  E.fillFromByteArray({
    { 1, 1, 1},
    { 1, 0, 0},
    { 1, 1, 1},
    { 1, 0, 0},
    { 1, 1, 1}
  });

  F.fillFromByteArray({
    { 1, 1, 1},
    { 1, 0, 0},
    { 1, 1, 1},
    { 1, 0, 0},
    { 1, 0, 0}
  });

  G.fillFromByteArray({
    { 1, 1, 1},
    { 1, 0, 0},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1}
  });

  H.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1},
    { 1, 0, 1},
    { 1, 0, 1}
  });
  
  I.fillFromByteArray({
    { 1, 1, 1},
    { 0, 1, 0},
    { 0, 1, 0},
    { 0, 1, 0},
    { 1, 1, 1}
  });
  
  J.fillFromByteArray({
    { 1, 1, 1},
    { 0, 1, 0},
    { 0, 0, 1},
    { 1, 0, 1},
    { 0, 1, 0}
  });
  
  K.fillFromByteArray({
    { 1, 0, 0},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 0},
    { 1, 0, 1}
  });
  
  L.fillFromByteArray({
    { 1, 0, 0},
    { 1, 0, 0},
    { 1, 0, 0},
    { 1, 0, 0},
    { 1, 1, 1}
  });
  
  M.fillFromByteArray({
    { 1, 0, 1},
    { 1, 1, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1}
  });
  
  N.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1},
    { 1, 0, 1},
    { 1, 0, 1}
  });
  
  O.fillFromByteArray({
    { 1, 1, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1}
  });
  
  P.fillFromByteArray({
    { 1, 1, 0},
    { 1, 0, 1},
    { 1, 1, 0},
    { 1, 0, 0},
    { 1, 0, 0}
  });
  
  Q.fillFromByteArray({
    { 1, 1, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1},
    { 1, 1, 1}
  });
  
  R.fillFromByteArray({
    { 1, 1, 0},
    { 1, 0, 1},
    { 1, 1, 0},
    { 1, 0, 1},
    { 1, 0, 1}
  });
  
  S.fillFromByteArray({
    { 0, 1, 1},
    { 1, 0, 0},
    { 0, 1, },
    { 0, 0, 1},
    { 1, 1, 0}
  });
  
  T.fillFromByteArray({
    { 1, 1, 1},
    { 0, 1, 0},
    { 0, 1, 0},
    { 0, 1, 0},
    { 0, 1, 0}
  });
  
  U.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1}
  });
  
  V.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 0, 1, 0}
  });
  
  W.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 0, 1},
    { 1, 1, 1},
    { 1, 0, 1}
  });
  
  X.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 0, 1, 0},
    { 1, 0, 1},
    { 1, 0, 1}
  });
  
  Y.fillFromByteArray({
    { 1, 0, 1},
    { 1, 0, 1},
    { 0, 1, 0},
    { 0, 1, 0},
    { 0, 1, 0}
  });
  
  Z.fillFromByteArray({
    { 1, 1, 1},
    { 0, 0, 1},
    { 0, 1, 0},
    { 1, 0, 0},
    { 1, 1, 1}
  });
  letters = {A,B,C,D,E,F,G,H,I,J,K,L,M,N,O,P,Q,R,S,T,U,V,W,X,Y,Z};
}

Letter MatrixAlphabet::getLetterTest(int index) {
  return letters[index % size(letters)];
}