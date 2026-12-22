#include "preview_score.hpp"
#include <stdexcept>

using namespace preview_score;

void check(bool condition) {
    if (!condition) throw std::logic_error("preview invariant failed");
}

int main() {
    // Same two inputs, two directions. A stationary third droplet blocks
    // only the route to the right-hand candidate.
    Scene s{15,{{3,{7,4},{7,4},{7,4}},
                {1,{4,4},{4,4},{4,4}},
                {2,{4,8},{4,8},{4,8}}},{}};
    check(s.lostProgress({2,6})==0);
    // Directly horizontal for the first input, diagonal for the second.
    check(s.lostProgress({10,4})>0);
    check(s.bodies[1].now==Point{4,4} && s.bodies[1].goal==Point{4,4});
    check(!s.safe({6,5},1) && s.safe({5,4},1));
    s.bodies[0].old={6,4};
    check(!s.safe({5,4},1));
    s.obstacles.push_back({1,{1,1},3});
    check(!s.safe({3,3},1) && !s.safe({15,1},1));
    check(expectedTail({4,4},30,false,true)==290);
    check(expectedTail({4,4},30,true,true)==30);
    check(expectedTail({4,4},30,true,false)==0);
}
