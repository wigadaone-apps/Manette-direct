#include "router_timer.hpp"
#include <chrono>
#include <cstdio>
#include <thread>
int main(int count, char** words)
{
    lunaone::apple::RouterTimer timer;
    timer.Measure(true, count > 1 ? words[1] : "1.1.1.1");
    std::this_thread::sleep_for(std::chrono::milliseconds(4500));
    std::printf("%s : %.3f ms\n", count > 1 ? words[1] : "1.1.1.1", timer.Usual());
}
