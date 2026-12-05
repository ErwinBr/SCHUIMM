# Audio

## Overview

| Part | Library | Notes |
|---|---|---|
| `SoundData`: decoded PCM (float, mono or stereo, any rate) | `schuimm_core` (`Core/Audio`) | CPU-side, like `Image` |
| `decodeWav`, `loadSound`: WAV decoding, `ResourceCache<SoundData>` loader | `schuimm_resource` (`Resource/Audio`) | no audio API |
| `decodeVorbis`, `VorbisStream`, `vorbisDuration`: Ogg Vorbis (stb_vorbis) | `schuimm_resource` (`Resource/Audio`) | no audio API |
| `GameAudio`, `MusicPlayer`: a game session's sounds and music | `schuimm_adventure` (`Source/Adventure`) | uses an `AudioDevice` if there is one |
| `AudioDevice`, `Sound`, `SoundInstance`, `Mixer`, `AudioBackend` | `schuimm_audio` (`Source/Audio`) | no audio API; testable headless |
| `createMiniaudioAudioDevice`: output through miniaudio | `schuimm_audio_miniaudio` (`Source/Audio/Miniaudio`) | the only user of `miniaudio.h` |

The audio layer is independent of graphics. The application layer only knows the
`AudioDevice` interface: `Application::Services::audio`, which is optional.

## Choice of backend

SCHUIMM uses **miniaudio's low-level device API** (`ma_context`, `ma_device`) behind its own
interface. Everything else is SCHUIMM code: the mixer, voices, decoding, resampling and the
threading contract.

Alternatives considered:
* **Native backends** (WASAPI, CoreAudio, ALSA/PulseAudio/PipeWire): full control, but three
  device implementations to write and maintain, and Linux alone has several audio stacks.
  miniaudio already implements them in one maintained, single-file C library.
* **miniaudio's high-level engine** (`ma_engine`, `ma_sound`): less code, but its own mixer,
  decoders, resource manager and threads would decide allocation, threading and formats, and
  would be hard to keep behind a SCHUIMM interface. All of that is compiled out
  (`MA_NO_ENGINE`, `MA_NO_NODE_GRAPH`, `MA_NO_RESOURCE_MANAGER`, `MA_NO_DECODING`,
  `MA_NO_ENCODING`, `MA_NO_GENERATION`).

Backends compiled in: WASAPI and DirectSound (Windows), CoreAudio (macOS), PulseAudio and ALSA
(Linux; PipeWire is reached through its PulseAudio server), and the null backend.
* On Linux the libraries are loaded at run time, so building needs no audio packages.
* On macOS the frameworks are linked directly (`MA_NO_RUNTIME_LINKING`), so every CoreAudio call
  is checked against the 10.13 deployment target at compile time.

miniaudio is public domain or MIT-0 (see [`ThirdParty/README.md`](../../ThirdParty/README.md)).

Replacing miniaudio later means implementing `AudioBackend` (start, stop, sample rate, names)
for another API; the mixer and the API above it stay.

## Formats

`decodeWav` supports RIFF/WAVE files with:
* uncompressed PCM: 8-bit unsigned, or 16-, 24- or 32-bit signed integer;
* 32-bit IEEE float;
* `WAVE_FORMAT_EXTENSIBLE` when its sub-format GUID is exactly `KSDATAFORMAT_SUBTYPE_PCM` or
  `KSDATAFORMAT_SUBTYPE_IEEE_FLOAT` (all 16 bytes are compared);
* mono or stereo at 1–384 kHz.

The decoder is strict about what it accepts. Each of these fails with `InvalidData`, and the
message names the file and the reason:
* compressed codecs (ADPCM, µ-law, MP3-in-WAV, ...) and unknown sub-format GUIDs;
* more than two channels, or a block alignment that does not match channels × sample size;
* in `WAVE_FORMAT_EXTENSIBLE`:
  * an extension shorter than 22 bytes;
  * valid bits per sample outside 1..container size (float: exactly 32);
  * a channel mask that assigns more speakers than there are channels (fewer is allowed);
* a data chunk that is not a whole number of frames, or holds no frames;
* a second `fmt ` chunk before the data, and truncated chunks.

Fewer valid bits than the container (20 bits in 24, 24 in 32) are supported. The format stores
them left-aligned with the padding bits low, so decoding at the container size gives the
correct values. Unknown chunks are skipped.

**Ogg Vorbis** (`Resource/Audio/VorbisDecoder`, stb_vorbis 1.22, see
[`ThirdParty/README.md`](../../ThirdParty/README.md)) is decoded from memory, mono or stereo:
* `decodeVorbis(bytes, name)` decodes a whole file into `SoundData` (effects, voice lines);
* `VorbisStream::open(bytes, name)` decodes a little at a time (`read`, `rewind`): only the
  compressed file and the decoder's state stay in memory, never the decoded recording;
* `vorbisDuration(bytes, name)` reads the length without decoding the audio.

Malformed files fail with `InvalidData`. No FLAC or MP3 ([KnownLimitations.md](KnownLimitations.md)).

**A whole decode is all or nothing.** `decodeVorbis` never returns a partly decoded recording:
* **Memory limit:** at most `maxDecodedVorbisBytes` (128 MiB of float samples, about 6 minutes of
  stereo at 44.1 kHz). A small compressed file can state, or decode to, far more (silence
  compresses extremely well), so the limit is checked against the length the file states before
  anything is reserved, and again while decoding. Longer recordings stream (the adventure layer
  streams Ogg files over 256 KiB, and all music).
* **Damage:** a decoding error, or fewer frames than the file states, fails as "damaged" or
  "truncated". This catches a file cut in the middle of a page, a file cut exactly between pages
  (it has no page marked as the last one any more) and overwritten packet data. stb_vorbis also
  checks every page's CRC: a page whose checksum is wrong counts as missing.
* A stream (`VorbisStream`) that meets the same damage ends there, and `failed()` says so.
  `AudioDevice` then ends the playback without looping it and logs a warning naming the file.

## Buses and pan

Every playback goes to one **bus**: `AudioBus::Effects`, `Speech` or `Music`. Its gain is

    playback volume × bus volume × master volume

all linear, all ramped over one audio period when they change, so a fade or a mute never
clicks. Muting a bus (volume 0) does not pause its playbacks: they play on silently and end when
they would have ended.

**Pan** is a balance from −1 (left) through 0 to +1 (right). At 0 both channels keep their gain,
so a stereo recording plays exactly as recorded. Towards +1 the left channel fades out linearly
(gain 1 − pan), towards −1 the right one (gain 1 + pan); the near channel stays at full gain.
Mono recordings are duplicated to both channels when converted, so the same law applies and a
centred mono sound is as loud as before. There is no positional (3D) audio.

## Streaming

`AudioDevice::stream(source, settings, bufferSeconds = 1)` plays an `AudioStreamSource` (the
adventure layer adapts `VorbisStream`) without decoding it whole:

* The playback owns a **ring buffer** (`StreamBuffer`) of about `bufferSeconds` of converted
  audio (stereo, device rate). It is filled before the voice starts, and `AudioDevice::update()`
  tops it up once per frame on the main thread: decoding, resampling and file data never touch
  the audio thread.
* The ring is single-producer, single-consumer: the main thread writes samples, then its write
  index (release); the audio thread reads the index (acquire), then the samples, then stores its
  read index (release). Neither side blocks or allocates.
* **Underruns:** if the buffer runs dry (the main thread stalled for longer than the buffer), the
  rest of the period is silent and an underrun is counted (`AudioDevice::underruns`); playback
  goes on where it was when data returns. Only "the producer has finished and the buffer is
  empty" ends a streaming voice, so an underrun is never mistaken for the end.
* **Looping** rewinds the source when it runs out, without a gap. **Pausing** stops consuming
  the buffer. Stopping and destruction follow the normal voice protocol: the buffer and source
  are released by `update()` only after the mixer has finished with them.
* **Cost on the main thread.** Filling allocates nothing once its scratch buffers have grown to
  their working size (they belong to the playback). Measured with the ActorDemo's music (Ogg
  Vorbis at 22.05 kHz, stereo, converted for a 48 kHz device), Release builds:

  | Machine | First fill (1 s of audio, when the playback starts) | Fill per 60 Hz frame (mean, worst) |
  |---|---|---|
  | MacBook (Apple M3, macOS) | 0.5 ms | 0.007 ms, 0.08 ms |
  | debian (Intel Pentium Gold G5500T, Linux, GCC) | 1.1 ms | 0.016 ms, 0.17 ms |
  | Windows laptop (Intel Core i5-12500H, MSVC) | 0.9 ms | 0.010 ms, 0.11 ms |

  So starting a track costs about a millisecond or less on the game thread, and keeping it playing
  costs almost nothing. There is no decoding thread; measure again before adding one.

## Adventure audio

The game resource names its recordings (`"audio": [{"id": "door_open", "file":
"Audio/door.wav"}]`). A recording is a file, not a playback; how it is played (effect, voice,
music) decides its bus. `GameAudio` (`Source/Adventure/GameAudio.h`) plays them for scripts:

* Recordings load when first played, never at startup. WAV files and Ogg Vorbis files up to
  256 KiB are decoded whole and cached; larger Ogg Vorbis files stream. The game build checks
  that every file exists and decodes (its headers).
* A script's `sound` value is a **playback handle**: a process-unique id, never reused, so a
  stale handle never controls a newer playback. Many playbacks of one recording can run at once.
* Without an `AudioDevice` (headless sessions, `--no-audio`, tests) playbacks are **simulated**:
  they run silently on the game clock for their recording's duration, so scripts behave the same.
* When a device has **no free voice** (all 32 busy) there is no voice stealing. A sound effect is
  simulated like above, so a script waiting for it goes on in time, and a warning naming the
  recording is logged. A voiced line shows its text ([Speech.md](Speech.md#voice)). A music
  request is refused (below).
* **Waiting.** `wait(sound)` completes when the playback plays out or is stopped; at once for one
  that already ended; several coroutines may wait for one playback; pausing holds the wait. A
  looping playback is refused (it never ends by itself). Cancelling the waiting coroutine leaves
  the sound playing.
* **Ownership.** A playback belongs to the execution owner of the coroutine that started it
  (room, actor, or session: items and interfaces run as the session). Finishing that coroutine
  stops nothing; destroying its owner (leaving the room, ending the session) stops the playback
  and cancels its waits.
* **Completion.** `GameAudio::update()` (in `AdventureRuntime::update`, before `publish()`) asks
  the device whether each voice has ended (the mixer's ended generation, so a newer playback on
  the same voice never looks like an older one). It records the outcome in the playback's
  completion token; `publish()` delivers it and the waiting coroutine resumes in the next
  scheduler update. No script runs on the audio thread, and nothing polls from the VM. A
  playback that ended is forgotten once its waiters are told: queries on its handle report a
  terminal playback (`is_playing` false, volume and pan 0).
* **Game pausing.** A playback keeps the pause context of the coroutine (or speech line) that
  started it, as it was then. While that context is frozen the device voice is held, or a
  silent playback's remaining time stops; `GameAudio` tracks this `frozen` state apart from the
  explicit `paused` one and holds the voice while either applies, touching the device only on a
  change. The pause natives call `GameAudio::syncFrozen()` after a change, so a voice is held
  (or released) from the `pause_game()`, `resume_game()` or `set_pauseable` call on, not from the
  next runtime update; the sync advances no time and completes nothing, and `update()` runs it
  first as well. A sound started in a frozen context (an `init()` during a pause) starts held. Music
  has no pause context and never freezes ([Adventure.md](Adventure.md#game-pausing)).

The script API is in [Adventure.md](Adventure.md#sounds).

## Music

A game session has **one logical music channel** (`MusicPlayer`,
`Source/Adventure/MusicPlayer.h`). Music belongs to the session: it plays on across room changes
and stops when the session ends. No room starts or stops it; the scripts decide. A track is a
recording of the game's `"audio"`; it always loops and plays on the music bus. An Ogg Vorbis
track streams whatever its size; a WAV track is decoded whole.

```python
func enter():
	play_music("kitchen_theme")       # The garden asks for its own theme the same way.

func storm():
	play_music("storm_theme", 2.0)    # Crossfades over 2 seconds.

func silence():
	stop_music(3.0)                   # Fades out over 3 seconds.
```

| Function | Effect |
|---|---|
| `play_music(id)`, `play_music(id, fade: float)` | makes `id` the track; with a fade it fades in (and the old track out) |
| `stop_music()`, `stop_music(fade: float)` | no track; the music stops, or fades out |
| `pause_music()` / `resume_music()` | pauses and resumes the music, including any fade in progress |
| `restart_music()` | plays the track again from the beginning, at full volume, unpaused; nothing without a track; refused (an error, nothing changes) without a free voice |
| `get_music() -> string` | the track, or `""` |
| `is_music_paused() -> bool` | whether `pause_music()` holds the music |

**The rules.**

* **The track** is the last track asked for. `get_music()` reports it from the moment it is asked
  for, while it fades in; after `stop_music()` it is `""` at once, while the old track fades out.
* **Asking for the track again does nothing.** It does not restart, does not change a fade in
  progress (not even its speed) and does not resume paused music: use `resume_music()` or
  `restart_music()`. This lets every room ask for its own music on entry: a neighbouring room
  with the same music does not interrupt it.
* **Another track** fades in while the old one fades out, both over the given time (a crossfade).
  Without music it simply fades in. A fade of 0 (or none) is immediate. A fade lasts at most
  3600 seconds, like room and interface fades; a negative, longer or non-finite fade is an error.
* **A track that is still fading out** (after `stop_music()` or a crossfade) is not restarted
  when it is asked for again: it fades back in from where it is.
* **Interruptions.** At most two playbacks exist. A new track that needs one while both are in
  use takes the place of the **quieter** one, which stops at once (on a tie, the one that is not
  the current track); the louder one fades out from where it is. So there is never a third voice
  and the loudest music never jumps. A track that has faded out is stopped and released.
* **Stopping during a crossfade** fades both playbacks out from where they are.
* **No voice, no change.** If the device has no free voice for a new track (or a restart), the
  request is refused with a runtime error and nothing changes: the current music, its fades and
  `get_music()` stay as they were. Music never silently becomes music nobody hears. (A session
  without a device simulates its music like any playback.)
* **Pausing** holds both playbacks and their fades; asking for another track while paused
  resumes the music and starts the crossfade.

**Fades.** A fade of `t` seconds takes `t` seconds, linearly, from wherever a playback's volume
is: an interrupted fade does not finish early. The volume is set once per game update
and ramped by the mixer over each audio buffer, so fades do not step audibly. The music
playbacks' volumes multiply with the `MUSIC` and `MASTER` bus volumes, so the player's volume
settings and the fades never interfere. Fades run on the game clock of
`AdventureRuntime::update` (before the playbacks are checked), like speech timers.

Music playbacks belong to no script owner: leaving a room never stops them, and they are not
`sound` handles a script can reach.

## API

```cpp
auto audio = createMiniaudioAudioDevice({}, logger);          // or nullptr: run silently
ResourceCache<SoundData> sounds(locator, loadSound);
auto chime = (*audio)->createSound(**sounds.load(chimeId));   // convert once, at load time
SoundInstance i = (*audio)->play(*chime, {.volume = 0.8f, .loop = false, .bus = AudioBus::Effects});
(*audio)->pause(i); (*audio)->resume(i); (*audio)->setVolume(i, 0.5f); (*audio)->stop(i);
(*audio)->state(i);              // Playing, Paused or Stopped
(*audio)->setPan(i, -0.5f);      // balance, see "Buses and pan"
(*audio)->setMasterVolume(0.7f);
(*audio)->setBusVolume(AudioBus::Music, 0.5f);
SoundInstance s = (*audio)->stream(std::move(source), {.loop = true, .bus = AudioBus::Music});
```

* `createSound` converts `SoundData` to the device format on the calling (main) thread:
  stereo float at the device's sample rate, with linear-interpolation resampling. Playback then
  only copies samples.
* Up to 32 voices play at once (`Mixer::voiceCount`). `play` returns an invalid instance when
  all are busy.
* `SoundInstance` is a value handle `{voice, generation}`. After its playback ends it is
  stale: `state()` reports `Stopped` and control calls are ignored, even if the voice has
  been reused.
* Per-playback volume and master volume are linear gains. Changes are ramped over one audio
  buffer to avoid clicks. The mix is clamped to [−1, 1].
* `pauseAll` / `resumeAll` silence the output without changing the playbacks' own states. The
  `Application` calls them when it is suspended and resumed.
* `update()` reclaims voices whose playback ended and releases their sounds. The `Application`
  calls it once per frame.
* **Positions and offsets** (session snapshots, [Snapshots.md](Snapshots.md#audio)):
  `playbackPosition(i)` is where the playback is in its recording, in seconds, counting what has
  been *heard*: the mixer publishes each voice's next frame (whole sounds) or the device frames
  it has consumed (streams) after every period. A stream's read-ahead (decoded but still in its
  ring buffer) is never counted. A whole looping sound reports its position within the current
  iteration; a looping stream counts on past its end, and the adventure layer wraps it by the
  recording's duration. Empty once the playback ended, and for a stale handle.
  `PlaybackSettings::startSeconds` starts a playback part-way: a whole sound at that frame (within
  the loop when looping; past the end of a single play it ends at once), a stream by seeking its
  source (`AudioStreamSource::seek`, `VorbisStream::seek` with `stb_vorbis_seek`) before the
  first fill. A source that cannot seek plays from the start, with a warning.

## Threading model

Two threads touch audio:

* **Main thread** (owner): every `AudioDevice` call, loading and decoding (`loadSound`) and
  conversion (`createSound`). Nothing here waits for the audio thread.
* **Audio thread** (miniaudio's): calls `Mixer::mix()` once per period (about 10 ms requested)
  and nothing else.

They communicate without locks, through fixed state that cannot overflow:

* **Main → audio:** per voice, atomics for the playback's generation, sound or stream buffer,
  loop flag, bus, desired state (playing, paused or stopped), volume and pan; plus the bus
  volumes, the master volume and "all paused".
  Controls are *state*, not events: `mix()` reads the latest values once per period, and a newer
  value simply supersedes an older one. No control call can be dropped, so `state()` and
  `volume()` always report what the next period applies.
* **Audio → main:** per voice, an atomic "ended generation" is written when a playback finishes or
  has been stopped, and an atomic position: the playback's generation and frame packed into one
  lock-free 64-bit word (so the main thread never pairs one playback's frame with another's
  generation). A stream's frame count wraps at 2^32; `update()` extends it to 64 bits once per
  frame.

A new playback is published by writing its sound, loop flag, volume and state, and then its
generation (release). `mix()` reads the generation (acquire) and starts a playback whenever it
differs from the one it last started on that voice. Play requests are therefore never lost or
merged:
* Every `play()` takes a different free voice. Several plays in one frame use several voices
  and all start in the same period.
* A voice is free again only after its ended generation equals its last generation. `mix()`
  writes that only after it has started and finished that playback, so a published playback can
  never be overwritten before the audio thread has seen it.
* A new generation always differs from the voice's previous one, also when the 32-bit counter
  wraps (checked by an assertion).
* A play followed by a stop before the next period is registered and ended at once, so its voice
  is freed by `update()` and nothing of it is heard.

The only refusal is reported: when all 32 voices are busy, `play()` returns an invalid
instance.

`mix()` therefore never blocks, allocates, frees memory or performs I/O. Voices refer to their
sound through a raw pointer. The owning `std::shared_ptr` stays in the main thread's voice
slot, which releases it in `update()` only after the ended generation shows that the audio thread
no longer reads the sound. Freeing therefore never happens on the audio thread.
ThreadSanitizer runs of the audio tests report no data races (see
[ManualTesting.md](ManualTesting.md)).

## Ownership and lifetime

* `AudioDevice` owns the backend stream and the mixer. Its destructor stops the stream first
  (miniaudio joins its thread), then releases everything.
* Sounds are immutable and shared (`std::shared_ptr<const Sound>`). They hold no reference to
  the device and may outlive it. A sound created for one device plays only on a device with the
  same sample rate.
* The device must be destroyed before the platform layer. The demo destroys it after the
  application and before the graphics device (see [Lifecycle.md](Lifecycle.md)).
* There is no global audio state; several devices could coexist.

## Without an output device

`createMiniaudioAudioDevice` fails (`Unsupported`) when no platform backend can open an output
device. It does not fall back silently to the null backend. Applications decide what to do; the
EngineDemo logs a warning and runs without sound (`--no-audio` does the same deliberately).

`AudioDeviceSettings{.nullBackend = true}` selects miniaudio's null backend: a real audio thread
that consumes samples at the device rate without hardware. The headless unit tests use it, so
the actual miniaudio code path runs on every CI job.
