#pragma once
#include "Editor/Resources.h"
#include <mutex>

namespace kit {
// A single worker owns its decoder, streaming playback and device. Closing
// or hiding a preview stops the worker before another recording can start.
class RecordingPreview {
    std::mutex mutex_;
    std::string status_;
    std::atomic_bool close_{false};
    std::future<void> worker_;
    void run(const schuimm::editor::Project&,const std::string&,std::uint64_t,bool);
    void status(std::string message);
public:
    enum Request { Stop,Play,Pause };
    std::atomic<Request> request{Stop};
    std::atomic_int volume{60};
    RecordingPreview(schuimm::editor::Project,std::string,std::uint64_t,bool silent=false);
    ~RecordingPreview();
    std::string status();
};
}
