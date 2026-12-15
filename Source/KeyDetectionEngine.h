#pragma once
#include "Model.h"
inline int detectKey(Profile x) {
    static const double weights[2][12] = {
        {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88},
        {6.33, 2.68, 3.52, 5.38, 2.6, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17}};
    double best = .00001;
    int key = -1;
    for (int k = 0; k < 24; k++) {
        double score = 0;
        for (int j = 0; j < 12; j++)
            score += x[(k + j) % 12] * (weights[k / 12][j] - (k < 12 ? 3.48 : 3.71));
        if (score > best) {
            best = score;
            key = k;
        }
    }
    return key;
}
