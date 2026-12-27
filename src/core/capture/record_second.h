// The second screen's picture as a video (`screen2 record FILE.mp4`, tools/screen2_video.py): 30 pictures a second, no sound, on the
// clock of the recording of the main picture. For tests and films: it reads the picture back on the main thread, which costs time.
#pragma once

#include <string>

namespace core::record
{
    std::string secondStart(const std::string &path); // the control channel's answer
    void secondFrame();                               // main thread, once a host frame; one test while nothing records
    std::string secondStop();
}
