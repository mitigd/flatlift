#include "win32/d3d/PresentTiming.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <unistd.h>

static std::vector<long long> fields(const std::string& line) {
    std::vector<long long> result;
    std::istringstream input(line);
    std::string word;
    while (std::getline(input, word, ',')) result.push_back(std::stoll(word));
    assert(result.size() == 23);
    return result;
}
int main() {
    using namespace DxvkBridge;
    char path[] = "/tmp/flatlift-present-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0); close(fd);
    setenv("FL_PRESENT_TIMING_FILE", path, 1);
    assert(PresentTimingEnabled());
    PresentTimingSample first;
    first.object = 0x1234; first.kind = 9; first.width = 1920; first.height = 1200;
    first.windowed = false; first.guestHz = 72; first.hostHz = 144;
    first.entry = 1000000000; first.paceBegin = first.entry + 1000;
    first.paceEnd = first.entry + 2000000; first.nativeBegin = first.entry + 2001000;
    first.nativeEnd = first.entry + 3000000; first.paced = true;
    first.period = 13888888; first.requestedSleep = 1900000; first.wakeLate = 99000;
    auto second = first;
    second.entry += 20000000; second.paceBegin += 20000000; second.paceEnd += 20000000;
    second.nativeBegin += 20000000; second.nativeEnd += 20000000;
    // Completion order may differ from entry order; dump in timestamp order.
    RecordPresentTiming(second);
    RecordPresentTiming(first);
    FlushPresentTiming();
    auto third = second; third.object = 0x5678;
    RecordPresentTiming(third);
    FlushPresentTiming();
    std::ifstream file(path);
    std::string line;
    assert(std::getline(file, line) && line.find("native_present_ns") != std::string::npos);
    assert(std::getline(file, line)); auto a = fields(line);
    assert(a[0] == 1 && a[1] == 0 && a[11] == 0 && a[12] == 0 && a[13] == 0);
    assert(a[14] == 1000 && a[19] == 1999000 && a[20] == 1000 && a[21] == 999000);
    assert(a[22] == a[14] + a[19] + a[20] + a[21]);
    assert(a[15] == 1 && a[16] == 13888888 && a[17] == 1900000 && a[18] == 99000);
    assert(std::getline(file, line)); auto b = fields(line);
    assert(b[0] == 2 && b[1] == 20000000 && b[11] == 1 && b[12] == 20000000 && b[13] == 17000000);
    assert(std::getline(file, line)); auto c = fields(line);
    assert(c[0] == 3 && c[2] == 0x5678 && c[11] == 0);
    assert(!std::getline(file, line));
    file.close(); unlink(path);
}
