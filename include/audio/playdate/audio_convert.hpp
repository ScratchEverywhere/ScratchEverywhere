#pragma once
#include <memory>
#include <string>

namespace PlaydateAudio {

std::string cachePath(const std::string &mp3Path);

bool cacheValid(const std::string &pdaPath);

class Converter {
  public:
    enum class Status { Working,
                        Done,
                        Failed };

    Converter();
    ~Converter();
    Converter(const Converter &) = delete;
    Converter &operator=(const Converter &) = delete;

    bool begin(const std::string &mp3Path);
    Status step(int budgetMs);
    int seconds() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace PlaydateAudio
