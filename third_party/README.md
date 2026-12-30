# Third-party notices

Steam Frame Dictation is MIT licensed; see the root LICENSE.

- TinyASR (statically linked) and its model `tinylid.bin`: Apache License 2.0, see
  `tinyasr-LICENSE`. Release builds use commit `c2e03f26442ab2e4b9e14c3919a85eede2f86d84` of
  https://github.com/dkaraush/tinyasr, unmodified. The installer downloads its speech models, under the same license,
  from https://huggingface.co/TelegramMessenger/TinyASR. They were trained primarily on
  [YODAS v3](https://huggingface.co/datasets/espnet/yodas3) (ESPnet, CC BY 3.0).
- Silero VAD model `silero_vad.onnx`: MIT, see `silero-vad-LICENSE` and
  https://github.com/snakers4/silero-vad.
- `gamescope/gamescope-input-method.xml`: Gamescope's input-method protocol; its license is in the file.
- `openvr/openvr_capi.h`: from Valve's OpenVR 2.15.6, https://github.com/ValveSoftware/openvr, BSD 3-Clause, see
  `openvr/LICENSE`. The OpenVR library itself is SteamOS's.
- The way text is given to Gamescope and to the nested KDE Desktop follows what
  [Steam Frame Full Keyboard](https://github.com/TaiKeid/steam-frame-full-keyboard) (MIT, Copyright (c) 2026 TaiKeid
  and contributors) found out and documented.

Builds with `BACKEND=whisper` use whisper.cpp / ggml (MIT, see `whisper.cpp-LICENSE`) and OpenAI's Whisper model
weights (MIT, see `whisper-model-LICENSE`). Releases contain neither.

SteamOS feedback sounds are referenced from the user's existing Steam installation;
we do not bundle them. System tools and system libraries are provided by SteamOS,
not included in our tarball.
