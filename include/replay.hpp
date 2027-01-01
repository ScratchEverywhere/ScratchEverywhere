#pragma once
#include <cstdint>
#include <string>
#include <timer.hpp>
#include <utility>
#include <vector>

struct ScriptThread;

namespace Replay {
void onFastPass(uint64_t taken);
double timerReading(double value);
std::string username(const std::string &actual);
bool replaying();
bool replayingBaseRecording();
bool recording();

bool soundOff();

void configure(const std::string &replayFile, const std::string &id, double budgetMs, const std::string &recordFile);
void setCliRealTime(bool realTime);

void armRecording(bool armed);
bool recordingArmed();

void startReplay(const std::string &file, const std::string &projectPath, bool realTime);
void cancelPending();

bool begin();
void end();

std::pair<bool, bool> stepFrame(ScriptThread &monitorThread);

bool suppressingRealInput();

struct Recording {
    std::string path;
    std::string name;
    int frames = 0;
    double framerate = 30;
    bool valid = false;
    long modified = 0;
};
std::string projectKey(const std::string &projectPath);
std::vector<Recording> listRecordings(const std::string &projectPath);
bool deleteRecording(const std::string &path);
std::string renameRecording(const std::string &path, const std::string &newName);

struct Status {
    enum class Mode { Idle,
                      Recording,
                      Replaying } mode = Mode::Idle;
    int frame = 0;
    int totalFrames = 0;
    double seconds = 0;
    double totalSeconds = 0;
    int divergedAt = -1;
    bool realTime = false;
    double speed = 1;
};
Status status();

void stepFrames(int count);
void changeSpeed(int direction);
bool consumeStepPause();

class DrawScope {
  public:
    DrawScope();
    ~DrawScope();
    DrawScope(const DrawScope &) = delete;
    DrawScope &operator=(const DrawScope &) = delete;

  private:
    Timer timer{false, true};
    bool active = false;
    bool counted = false;
};

double recordFrameClock();
void recordFrameInputs(bool polled);
void recordPass();
void recordFrameEnd();
void recordControl(const std::string &type);
void recordAnswer(const std::string &text);
void finishRecording();
} // namespace Replay
