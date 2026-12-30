#include "RecordingPreview.h"
#include "Audio/Miniaudio/MiniaudioAudioDevice.h"
#include "Resource/Audio/VorbisDecoder.h"
#include "Resource/Audio/WavDecoder.h"
#include "Editor/Inventory.h"
#include "Platform/FileSystem/Path.h"
#include <thread>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
namespace {
class RecordingStream final : public AudioStreamSource {
    std::unique_ptr<VorbisStream> stream;
public:
    explicit RecordingStream(std::unique_ptr<VorbisStream> value):stream(std::move(value)) {}
    int channels() const override { return stream->channels(); }
    int sampleRate() const override { return stream->sampleRate(); }
    std::size_t read(float* out,std::size_t frames) override { return stream->read(out,frames); }
    bool rewind() override { return stream->rewind(); }
    bool seek(std::size_t frame) override { return stream->seek(frame); }
    std::size_t frameCount() const override { return stream->frameCount(); }
    bool failed() const override { return stream->failed(); }
    std::string_view name() const override { return stream->name(); }
};
}
RecordingPreview::RecordingPreview(Project project,std::string file,std::uint64_t hash,bool silent)
{
    status_="Reading "+file;
    try {
        worker_=std::async(std::launch::async,[this,project,file,hash,silent] {
            try { run(project,file,hash,silent); }
            catch (const std::exception& e) { status(e.what()); }
        });
    } catch (const std::exception& e) { status(e.what()); }
}
RecordingPreview::~RecordingPreview()
{
    close_=true;
    if (worker_.valid()) worker_.wait();
}
void RecordingPreview::status(std::string message)
{
    std::lock_guard lock(mutex_);
    status_=std::move(message);
}
std::string RecordingPreview::status()
{
    std::lock_guard lock(mutex_);
    return status_;
}
void RecordingPreview::run(const Project& project,const std::string& file,std::uint64_t hash,bool silent)
{
    if (project.assets!=".") if (auto s=checkChain(path::parent(project.descriptor),project.assets); !s) return status(s.error().message);
    if (auto s=checkChain(project.assetRoot(),file); !s) return status(s.error().message);
    const bool ogg=fold(file).ends_with(".ogg");
    auto data=fs::readFile(path::join(project.assetRoot(),file),ogg ? 128u<<20 : 32u<<20);
    if (!data) return status(data.error().message);
    if (sourceRevision({reinterpret_cast<const char*>(data->data()),data->size()})!=hash)
        return status("Audio changed. Refresh the project.");
    Logger log;
    std::unique_ptr<AudioDevice> device;
    SoundInstance voice;
    std::unique_ptr<VorbisStream> stream;
    std::optional<SoundData> pcm;
    if (ogg) {
        auto opened=VorbisStream::open(*data,file);
        if (!opened) return status(opened.error().message);
        stream=std::move(*opened);
    } else {
        auto decoded=decodeWav(*data,file);
        if (!decoded) return status(decoded.error().message);
        pcm.emplace(std::move(*decoded));
    }
    const auto rate=ogg ? stream->sampleRate() : pcm->sampleRate();
    const auto count=ogg ? stream->channels() : pcm->channels();
    const auto seconds=double(ogg ? stream->frameCount() : pcm->frameCount())/rate;
    const auto info=std::string(ogg?"Ogg Vorbis":"WAV")+"   "+std::to_string(data->size())+" bytes   "+
        std::to_string(rate)+" Hz   "+std::to_string(count)+" ch";
    auto time=[](double n){return std::to_string(int(n))+"."+std::to_string(int(n*10)%10);};
    bool active=false;
    while (!close_) {
        auto desired=request.load();
        if (desired==Stop && active) {
            device->stop(voice);
            active=false;
        } else if (desired==Play && !active) {
            if (!device) {
                auto result=createMiniaudioAudioDevice({silent},log);
                if (!result) return status(info+"   "+result.error().message);
                device=std::move(*result);
            }
            device->setMasterVolume(float(volume.load())/100.f);
            if (ogg) {
                if (!stream) {
                    auto reopened=VorbisStream::open(*data,file);
                    if (!reopened) return status(reopened.error().message);
                    stream=std::move(*reopened);
                }
                voice=device->stream(std::make_unique<RecordingStream>(std::move(stream)));
            } else {
                auto sound=device->createSound(*pcm);
                if (!sound) return status(sound.error().message);
                voice=device->play(*sound);
            }
            if (!voice.isValid()) return status("Audio playback unavailable.");
            active=true;
        }
        double position=0;
        if (device) {
            device->update();
            if (active) {
                device->setVolume(voice,1);
                device->setMasterVolume(float(volume.load())/100.f);
                if (desired==Pause) device->pause(voice);
                else device->resume(voice);
                auto at=device->playbackPosition(voice);
                if (!at) { request=Stop; active=false; }
                else position=*at;
            }
        }
        status(info+"   "+time(position)+" / "+time(seconds)+" s   "+(active ? desired==Pause ? "Paused" : "Playing" : "Stopped"));
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
}
}
