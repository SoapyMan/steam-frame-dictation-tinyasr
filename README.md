# Steam Frame Dictation (TinyASR)

Offline dictation on the Steam Frame, in the languages you speak.

This is a fork of [khvn26/steam-frame-dictation](https://github.com/khvn26/steam-frame-dictation) by Kim Gustyr. What it
changes:

- **[TinyASR](https://github.com/dkaraush/tinyasr) instead of Whisper `tiny.en`**: a phrase takes well under 0.2 s.
- **Over 70 languages**: the installer gets the models for yours, and the language of each phrase is detected.
- **Text goes in through Gamescope**, so it does not depend on the active keyboard layout and can be in any script.
- **Live text**: a panel in VR shows what is heard while you speak.
- **A dictionary** for names and words the model does not know.

MIT licensed. See [LICENSE](LICENSE) and [third-party notices](third_party/README.md).

## Install

In your console, run:

```sh
curl -fsSL https://raw.githubusercontent.com/SoapyMan/steam-frame-dictation-tinyasr/main/install.sh | bash
```

The installer takes the languages Steam, the Desktop and the system are set to, adds English, and downloads the speech
models for them, 30 to 40 MB each. To choose the languages yourself, now or later, name them:

```sh
curl -fsSL https://raw.githubusercontent.com/SoapyMan/steam-frame-dictation-tinyasr/main/install.sh | SFD_LANG=de,en bash
```

The installer copies the binary and models to:

```text
~/.local/share/steam-frame-dictation
```

and installs/enables the user service:

```text
~/.config/systemd/user/frame-dictation.service
```

Your settings are in `~/.config/steam-frame-dictation`, which upgrades and `--uninstall` leave alone. Restart the
service after a change:

- `options`: the languages. A new one needs its model, so run the installer with `SFD_LANG` instead.
- `options`, `OPTIONS=`: more [options](#command-line-reference), such as `--no-live-text`.
- `dictionary.txt`: [your own words](#dictionary).

It takes the place of the original Steam Frame Dictation, as both use the same service and folder.

Version check:

```bash
~/.local/share/steam-frame-dictation/bin/steam-frame-dictation --version
```

Uninstall:

```bash
~/.local/share/steam-frame-dictation/bin/steam-frame-dictation --uninstall
```
## How it works

- Idle by default.
- Focused on any text input UI element, press aux (side button) to start dictation.
- Chime means it is safe to speak.
- It is safe to make short pauses. The dictation continues committing the text.
- A long pause stops dictation. You hear a chime when it happens.
- Press aux while dictating to stop immediately, and send all recorded text + the Return key.

During active dictation, the service lowers system audio volume, then restores the previous volume when dictation stops.

The daemon exclusively grabs the aux input device while running. This means that, currently, default aux behaviors like pointer/passthrough shortcuts are disrupted while the service is active.

### Languages

[models.txt](packaging/models.txt) lists the codes. Some languages come in variants, such as `zh` and `zh-Hant`. The
first language counts when none is clear. Name only those you dictate in: fewer are easier to tell apart, and each
model takes memory.

Only English and Russian were tried by voice on a Steam Frame so far. French, German, Japanese, Polish and Ukrainian
were tried with two recordings each from [FLEURS](https://huggingface.co/datasets/google/fleurs), the others not at all.

With several languages, each phrase (up to a short pause) is recognized in the one it is spoken in. A phrase is in one
language as a whole: English names inside Russian speech come out in either script, which the dictionary can fix.

### Live text

While you speak, the text shows below your gaze, in the manner of Half-Life 2's closed captions: each phrase is a line,
amber (the game's color for the player) while it may still change and white once it is done. It is a SteamVR overlay, so
it shows over games, Steam and the Desktop. It costs about 30 MB of memory, and some CPU time only while you speak.
`--no-live-text` turns it off.

### Text output

- **Games, Steam and other Gamescope windows:** the text is inserted through Gamescope's input-method protocol.
- **SteamOS Desktop:** Gamescope cannot insert text there, so it is typed as keys, with the Desktop's US, Russian or
  Ukrainian layout switched on meanwhile. Add the layout in System Settings > Keyboard if yours is missing. Characters
  that none of them has are entered as Ctrl+Shift+U codes, about 0.1 s each: the codes show for a moment, and it takes
  applications that use IBus.

### Dictionary

Each line of `dictionary.txt` is `How to write it | how it is heard | more forms ...`:

```text
Half-Life: Alyx | +халф лайф аликс | half life alex
```

Every form is replaced, whole words only. A form after `+` is also a hint that makes the model expect the word; there
is room for 32, so keep them for words it gets wrong. To see what is heard, stop the service and run the program
[without `--quiet`](#command-line-reference).

## Design goals

- 0 idle CPU.
- Low memory footprint.
- As little warm-up as possible: the transcription model stays loaded when idle.
- User sees text as early as possible. Recording continues while earlier segments are transcribed and typed async.
- Recording/transcription pace allows to speak naturally.
- A comfortable ratio between transcription speed and accuracy is maintained.

## Performance

Time to recognize a phrase, measured on one Steam Frame with synthesized speech: four phrases of 2.5 to 4.6 s, the
median of three runs each. The pause that ends a phrase (0.35 s) and typing come on top.

| Engine | Time per phrase | Languages |
| --- | --- | --- |
| **TinyASR `en-ru-uk`**, 2 threads | **47–78 ms** | English, Russian, Ukrainian |
| Whisper `tiny.en`, built for the Frame's CPU (`i8mm`), 2 threads | 357–377 ms | English |
| Whisper `small` q8, built for the Frame's CPU, 4 threads | 697–723 ms | multilingual |
| Whisper `tiny.en`, generic ARM64 build as in the original, 2 threads | 1237–1283 ms | English |

The Whisper runs used an audio context of 768 and a limit of 32 tokens, as the original does. This is a small test, not
a benchmark of accuracy. Detecting the language adds up to about 0.03 s. On the Frame's GPU,
[tinyasr-gpu](https://github.com/pfrankov/tinyasr-gpu) was no faster than this on short phrases.

Known limits: very short words said alone may still give no text, and a word cut short may end in "...".

## Build

On ARM64 Linux with a C compiler, make, Rust, `wayland-scanner` and the development files of wayland-client, xcb and
pangocairo (the `steamrt4` ARM64 SDK container has all but Rust), with both repositories next to each other:

```bash
git clone https://github.com/dkaraush/tinyasr
(cd tinyasr && cargo build --release --features c-api)
make -C steam-frame-dictation/native
```

`TINYASR_DIR` and `TINYASR_LIB` name another checkout or library. `make BACKEND=whisper` builds the original engine
against whisper.cpp in `lib/whisper`. [release.yml](.github/workflows/release.yml) shows a whole release build.

## Service

The user service is:

```text
~/.config/systemd/user/frame-dictation.service
```

Common commands:

```bash
systemctl --user status frame-dictation.service
journalctl --user -u frame-dictation.service -f
systemctl --user restart frame-dictation.service
systemctl --user stop frame-dictation.service
systemctl --user start frame-dictation.service
```

After rebuilding:

```bash
systemctl --user restart frame-dictation.service
```

## Tuned defaults

Most of these were achieved via trial and error / manual testing:

- aux/side trigger: evdev key code `353`
- inference threads: `2`
- dictionary hint strength: `2`
- actionable pause: `0.35s`
- final pause: `3.0s`
- audio format: `16000 Hz`, mono signed 16-bit PCM
- chunk size: `1600 bytes`
- preroll: `0.3s`
- recorder warmup: `0.2s`
- silence threshold: RMS `100`
- no-speech timeout: `8.0s`
- segment filter: minimum `0.60s`, RMS `150`
- playback ducking: enabled, target volume `0.15`
- quiet mode: enabled for the service so runtime logs are suppressed

## Command-line reference

```bash
~/.local/share/steam-frame-dictation/bin/steam-frame-dictation --help
```

### General

| Flag | Behavior / default |
| --- | --- |
| `--help`, `-h` | Print help and exit. |
| `--version`, `-V` | Print build revision/version and exit. |
| `--uninstall` | Stop and disable the user service; remove its unit and `~/.local/share/steam-frame-dictation`. Leaves the source checkout intact; does not handle custom install prefixes. |
| `--quiet` | Suppress runtime logs, including errors. Off for direct invocation; on in the installed service. Without it, dictated text is logged. |
| `--dry-run` | Skip virtual keyboard creation and typing. Still grabs the trigger device, captures audio, transcribes, plays chimes, and ducks playback unless those are disabled separately. |

### Input and capture

| Flag | Behavior / default |
| --- | --- |
| `--device PATH` | Trigger evdev device; `/dev/input/by-path/platform-gpio-keys-event`. Exclusively grabbed while running. |
| `--key N` | Trigger key code; `353` (aux). |
| `--uinput PATH` | Virtual keyboard device; `/dev/uinput`. |
| `--source NAME` | PipeWire target passed to `pw-record`; defaults to the system microphone. |
| `--rate N` | Capture sample rate; `16000` Hz. **Keep at 16000**: recognition expects 16 kHz and does not resample other rates. |
| `--chunk-bytes N` | PCM read size; `1600` bytes. Audio is mono signed 16-bit PCM. |
| `--preroll-seconds N` | Audio retained before detected speech; `0.3` seconds. |
| `--recorder-warmup-seconds N` | Capture warmup before the start chime; `0.2` seconds. |

### Segmentation and filtering

| Flag | Behavior / default |
| --- | --- |
| `--actionable-pause-seconds N` | Silence before committing a segment; `0.35` seconds. |
| `--pause-seconds N` | Silence after speech before ending the session; `3.0` seconds. |
| `--no-speech-timeout N` | End the session if no speech is detected; `8.0` seconds. |
| `--silence-threshold N` | PCM RMS threshold for speech detection; `100`. |
| `--min-segment-seconds N` | Drop segments shorter than this before transcription; `0.6` seconds. |
| `--min-transcribe-rms N` | Drop segments below this whole-segment PCM RMS; `0`, with Whisper `150`. |

RMS values are in signed 16-bit PCM amplitude units, not dB. Segment duration includes any retained leading/trailing audio; these filters are not a speech-recognition confidence score.

### Recognition

| Flag | Behavior / default |
| --- | --- |
| `--asr-model PATH` | Unpacked TinyASR `.tzf` model, or a directory of them, of which those for `--lang` are used. |
| `--vad-model PATH` | Unpacked `silero_vad.onnx`. |
| `--lid-model PATH` | Unpacked `tinylid.bin`; needed for several languages. |
| `--lang CODE[,CODE...]` | Language of the model; `en`. Several: detected for each phrase. |
| `--asr-threads N` | Inference threads; `2`. |
| `--dictionary PATH` | Your own words; none. |
| `--dictionary-score N` | Strength of its hints; `2`. `0`: only replace. |

### Text output

| Flag | Behavior / default |
| --- | --- |
| `--text-output MODE` | `auto`; `gamescope` or `desktop` to always use that way. |
| `--text-socket NAME` | Gamescope's Wayland socket; `gamescope-0`. |
| `--display NAME` | Gamescope's X display, read to see the focus; `:0`. |

### Live text

| Flag | Behavior / default |
| --- | --- |
| `--no-live-text` | No panel in VR with the text while you speak. |

### Testing

| Flag | Behavior / default |
| --- | --- |
| `--transcribe-wav PATH` | Print the text of a 16 kHz mono 16-bit WAV and exit. |
| `--type-text TEXT` | Type TEXT into the focused window and exit. |

### Whisper

Only in builds with `BACKEND=whisper`, which also use `--lang` (one language).

| Flag | Behavior / default |
| --- | --- |
| `--whisper-model PATH` | Model file. Compiled default: `/home/steamos/voice-dictation/models/whisper/ggml-tiny.en.bin`. The service passes the installed model path explicitly. |
| `--whisper-threads N` | Inference threads; `4` (`2` in the service). |
| `--whisper-audio-ctx N` | Audio context size; `0` for full context (`768` in the service). |
| `--whisper-max-tokens N` | Token limit per segment; `0` for unlimited (`32` in the service). Lower limits can truncate output. |

### Audio feedback

| Flag | Behavior / default |
| --- | --- |
| `--duck-volume N` | Absolute playback volume cap while listening; `0.15`, where `1.0` is 100%. Not a multiplier of the current volume. |
| `--no-duck` | Disable playback ducking; otherwise enabled. |
| `--start-sound PATH` | Start chime; `/home/steamos/.local/share/Steam/steamui/sounds/recording_start.wav`. |
| `--end-sound PATH` | Stop chime; `/home/steamos/.local/share/Steam/steamui/sounds/recording_stop.wav`. |
| `--no-sounds` | Disable chimes; otherwise enabled. Short-pause commits are always silent. |

