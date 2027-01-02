#include "me_body.h"

namespace amr::body {

int speed_child(float speed, const float* limits, int count, int children, float down) {
    if (children < 2 || children > count) return -1;  // the node keeps its child
    int child = 0;
    while (child < children - 1 && !(speed <= limits[child])) ++child;
    if (child > 0) {
        const float below = limits[child - 1];
        if ((speed - below) / (limits[child] - below) <= down) --child;
    }
    return child;
}

}  // namespace amr::body
