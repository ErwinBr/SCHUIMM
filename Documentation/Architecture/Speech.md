# Speech

Characters, objects, items and the narrator speak with `say()`. A line is outlined text that
stands above its speaker, stays for a while and goes away; the script that said it waits until
then. Speech is an engine mechanism: the engine never decides when the player may skip, never
locks input and never queues lines. Conversations are ordinary scripts
([Conversations.md](Conversations.md)).

```python
func conversation():
	say(hero, "Have you seen my keys?")
	say(cook, "They're on the kitchen table.")
	say(hero, "Thanks!")
```

## Lines

`say(speaker, text)` shows `text` for `speaker` (any entity: an actor, a room object, an
interface object or an item) and **suspends the caller** until the line ends. `say(text)` is a
line without a speaker. `say(speaker, text, seconds)` and `say(text, seconds)` give an explicit
duration instead of the automatic one.

* **Sequential speech** needs nothing: each `say` waits for its line.
* **Concurrent speech** uses `spawn`: `spawn say(guard, "Stop!")` lets the caller continue.
* **One line per speaker.** A second `say` for the same entity replaces its line; the replaced
  `say()` is cancelled (its script does not continue). There is one line without a speaker at a
  time, replaced the same way. Guard against replacement with `is_speaking(hero)`.
* There is no queue: sequential calls already give sequential lines.

## When a line ends

| Ends by | The waiting `say()` |
|---|---|
| its timer (automatic advancement) | continues |
| `skip_speech()` or `skip_speech(speaker)` | continues |
| a new line of the same speaker | is cancelled |
| its speaker going away (the room is left) | is cancelled |
| its caller being cancelled (`cancel(task)`, the caller's owner ending) | (is the cancelled one) |
| the end of the game session | is cancelled |

**Skipping is not cancelling.** `skip_speech()` ends the lines speaking at that moment
successfully, so their scripts go on with the next statement. A line that starts because a
skipped line ended is not affected by the same call. `skip_speech()` without lines does nothing.
The engine never skips by itself: the game decides, for example on a click:

```python
var advance_on_click: bool = False

func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if advance_on_click and is_speaking():
		skip_speech()
		return
	# The game's normal click handling.
```

**Duration.** A line without an explicit duration stays for its characters (code points) at the
speech speed, plus half a second for reading, and at least one second:
`max(1.0, 0.5 + characters / speed)`. The speed is in **characters per second** (1 to 1000;
`set_speech_speed`); higher is faster. An explicit duration (0 or more seconds) replaces the
calculation. Timers run on the game clock of `AdventureRuntime::update`, so a suspended
application pauses speech. With the game paused (`pause_game()`), a line's timer and voice freeze
with its speaker, or, for a line without a speaker, with the coroutine that said it
([Adventure.md](Adventure.md#game-pausing)); `skip_speech` still ends it.

**Manual advancement.** With `set_speech_auto_advance(False)` (or `"auto_advance": false`), every
line that starts stays until it is skipped or cancelled, explicit durations included. Both the
speed and the advancement are captured when a line starts: changing them never ends or restarts a
line already on screen. Re-enabling automatic advancement applies to the next line; the current
one still waits for a skip.

## Voice

`say(speaker, text, voice)` and `say(text, voice)` give a line a recording: `voice` is the id of
a recording in the game's `"audio"` ([Audio.md](Audio.md)). The voice plays on the speech bus
while the text is shown.

```python
say(cook, "Soup's ready!", "cook_soup")
say("Meanwhile, in the cellar...", "narrator_cellar")
```

* **Timing.** With automatic advancement a voiced line lasts exactly as long as its recording,
  not as long as its text. With manual advancement it stays until it is skipped, after the voice
  has ended too.
* **The voice belongs to its line.** Skipping, replacing or cancelling the line stops its voice;
  nothing else does. A muted or quiet speech bus changes nothing about the timing.
* **Checked ids.** A literal id that the game does not declare is a build error
  (`Unknown audio 'x' in game 'y'.`); a computed id is checked when the line starts (a runtime
  error).
* **A failed line changes nothing.** If the recording cannot be loaded, that `say()` fails
  before it touches anything: the speaker's current line goes on.

**Preferences.** Players may want text, voice or both; the game offers the choice and sets it:

| Function | Effect on lines that start later |
|---|---|
| `set_speech_text_enabled(on: bool)` / `is_speech_text_enabled() -> bool` | off: voiced lines show no text |
| `set_speech_voice_enabled(on: bool)` / `is_speech_voice_enabled() -> bool` | off: no recording plays; lines are timed by their text |

Both are on at the start of a session. They are captured when a line starts, like its timing.
**A line hides its text only when its recording is heard.** A line without a recording always
shows its text, so with both preferences off every line is still shown (and timed by its text).
A voiced line whose recording cannot be heard (no audio device, or every voice busy) shows its
text too, still timed by its recording. A line whose text is hidden is not drawn, but it is
still a line: `is_speaking()` reports it and `skip_speech()` ends it.

## Talking animations

An actor resource may name a talking animation (`"speech": {"animation": "talk"}`,
[Actors.md](Actors.md)). When a line of a standing actor starts, the actor plays that animation
on its base [channel](Animation.md#playback-channels) (in its current facing, like every actor
animation); other channels, such as a face or a gesture, play on. When the line ends, by any means, the actor
returns to its idle animation only if the line's request is still the actor's **latest animation
request** and the actor is not walking. The line remembers the actor's animation selection
([Actors.md](Actors.md), "Two identities"), so:

* a `set_direction` during the line is not a new request: the actor goes on talking in the new
  direction, and the end of the line still returns it to idle;
* an actor that **walks** while it speaks walks with its walk animation, and keeps walking when
  the line ends; an actor that is already walking when the line starts does not play the talking
  animation at all (speech never stops a walk);
* **any other animation request** during the line takes over and stays when the line ends. That
  includes the talking animation requested again after another one (`talk`, then `gesture`, then
  `talk`): the last `talk` is the designer's, and the line leaves it alone;
* a `play_animation` of the talking animation *while the line's* plays is a no-op, not a new
  request: the end of the line ends it. Equally, if the actor already plays the talking animation
  when the line starts (selected by the designer), the line's request is a no-op and the line
  leaves the animation alone at its end.

There is no animation stack and no priority: the latest request wins, and the end of a line only
undoes its own talking animation.

### On a channel of its own

```json
"channels": ["speech"],
"speech": { "animation": "talk", "channel": "speech" }
```

`channel` (with `animation`; checked when the actor loads: `"base"` or one of its declared
`channels`) plays the talking animation on that channel instead of base, typically a mouth or a
face over whatever the body does. Base and every other channel are left alone, so:

* the actor talks **while it walks**, gestures or plays anything else on base; a walk does not
  end the talking, and the line's end does not touch base (no return to idle);
* the channel shows above or below the others by the usual [precedence](Animation.md#playback-channels)
  (the latest started playback is on top).

The line owns the **playback its request started** on that channel (not the animation name):

* if the talking animation is already playing there when the line starts (a script's), the
  request is a no-op and the line owns nothing: the talking stays after the line;
* a script's `play_animation` of another animation there, or `stop_animation` of it (and then
  perhaps a `play_animation` of the talking animation again), takes the channel over: the line's
  end leaves it alone. A `play_animation` of the talking animation while the line's plays is a
  no-op, so the line still owns it;
* turning keeps the playback when the new direction's clip loops like the old one; when it does
  not, the old playback ends as "replaced" and a new one goes on ([Animation.md](Animation.md#turning)),
  and the line owns that one instead.

When the line ends, by any means, the channel is **stopped** if it still plays (or pauses, or
holds the end of) the line's playback: it contributes nothing again, and what is beneath shows.

### Consecutive lines

The talking animation of a line that ends is released only **once the frame's scripts have
run**, like the idle after an arrival ([Adventure.md](Adventure.md)). A new line of the same
speaker started in that frame (the next `say` of a conversation) with the same talking animation
on the same channel **takes the playback over** instead of restarting it: the mouth goes on
moving from line to line, and only the last line's end releases it. On base this keeps the
talking animation selected (no idle frame between the lines). Only a talking animation that is
still the line's own **and still playing or paused** is handed on. One that is no longer the
line's (a script played something else, or another animation of the same clip, on its channel)
hands nothing on; one that finished during the line (a clip that does not loop, holding or
released) is cleaned up as at any line's end, and the new line plays the talking animation again
from the beginning, as its own. A talking animation paused by `pause_animation` goes on paused.

A paused game freezes the line's timer and its actor's channels together (a pauseable actor);
a channel paused by `pause_animation` stays paused. Objects, interface objects and items speak
without a talking animation.

Tests: `ActorLoader_ReadsSpeechStyles` (the format), `Voice_TalkingOnAChannelOfItsOwn` (base
untouched, walking, a gesture on base, cancel, consecutive lines),
`Voice_ALineOwnsOnlyThePlaybackItStartedOnItsChannel` (scripts taking the channel over, a
no-op request, turning across looping), `Voice_LogicalAnimationsSharingAClipArePlaybacksOfTheirOwn`
(another animation of the talking clip, on base and on a channel),
`Voice_OnlyAnActiveTalkingAnimationGoesOnIntoTheNextLine` (looping, finished with hold and
release, paused), `Voice_PausingFreezesTheTalkingChannelWithTheLine`,
`Speech_RestoredLinesOwnTheirTalkingChannel` (snapshots, invalid records, a room change) and
`Speech_RestoredLinesKeepFinishedAndReplacedTalking`.

## Ownership

A line belongs to its speaker and to the call that said it:
* room actors' and room objects' lines end when the room is destroyed;
* items' and interface objects' lines survive room changes, like the entities;
* a line without a speaker ends with its caller (for example when its room-owned coroutine is
  cancelled with the room) or with the session;
* cancelling a caller removes its own line only; a stale cancellation can never touch a newer
  line of the same speaker (each line has its own completion token).

## Look

The game's `"speech"` settings ([ResourceFormats.md](ResourceFormats.md#the-game-resource))
give the defaults: font, colour, outline colour and width, maximum width, screen margin, speed and
advancement. Without a speech font the first declared font is used; without fonts, lines are
timed but not drawn. An entity's resource may override the font, colours, outline and offset
(`"speech"` in actor, object and item resources), and scripts may override them per instance
(`set_speech_color(cook, "#FF8080")`, `set_speech_font`, `set_speech_outline_color`,
`set_speech_outline_width`, `set_speech_offset`). A room entity's overrides end with it; an item
or interface object keeps them. Getters report the effective setting.

## Position

Every frame, a line's **anchor** is found in virtual-screen coordinates:

1. an explicit position (`set_speech_position(target, p, SpeechSpace.ROOM | SpeechSpace.SCREEN)`;
   `set_narration_position(p, space)` for lines without a speaker);
2. otherwise the speaker's origin plus its speech offset (scripted, else from the resource). An
   offset is scaled per axis by the speaker's effective scale (manual and perspective scale), so it stays at
   the same place on its artwork;
3. otherwise above the speaker's current artwork (its frame, sprite or text), centred, 6 pixels
   above the top;
4. otherwise (no artwork) at the speaker's origin.

Room positions go through the camera, and a room speaker's offset and artwork through its own
projection (parallax and zoom factor, [Rooms.md](Rooms.md#projection-and-appearance)); an offset
is never turned or mirrored with the artwork, while the automatic position stands above the
artwork as it is drawn, turned (actors included): the box of the turned artwork itself, a rig
part by part, so a turned rig's line stands just above its highest turned part, not above a
turned box of the whole rig. The text itself always stays upright. Interface objects and items use their scene's screen
position. An item that is in no visible scene, and a line without a speaker, stand at the default
narration point: the screen centre, one third down.

The line is laid out with the game's maximum width, narrowed to the screen width minus both
margins, and stands **centred above its anchor** (its bottom edge on the anchor). It then moves
inside the screen margins if it fits. A line taller than the screen keeps its top at the margin
and overflows at the bottom. Speech is never paginated, never shrunk and never moved apart from
other lines. Its glyphs keep their pixel size: actor scale, camera zoom and room size do not
change it. With `pixel_perfect` the line's corner is rounded to whole pixels.

## Drawing

`AdventureRuntime::drawSpeech(renderer)` draws every line in screen space, after the interface
scenes and before the software cursor: speech stands above the interface, the cursor above
speech. Lines are never picked and never block clicks. Drawing reads only: it advances no timer.

## Frame order

`AdventureRuntime::update(dt)` advances movement and animation, then the audio playbacks, then
the speech timers (so a voiced line ends in the same update as its recording), then publishes the recorded outcomes (completions, cancellations) to their waiters. The waiting
scripts resume in the following scheduler update.
