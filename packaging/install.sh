#!/usr/bin/env bash
set -euo pipefail

APP_NAME="steam-frame-dictation"
SERVICE_NAME="frame-dictation.service"
INSTALL_DIR="${STEAM_FRAME_DICTATION_PREFIX:-$HOME/.local/share/$APP_NAME}"
SERVICE_DIR="$HOME/.config/systemd/user"
SERVICE_PATH="$SERVICE_DIR/$SERVICE_NAME"
# The user's own settings: kept by upgrades and --uninstall.
CONFIG_DIR="$HOME/.config/$APP_NAME"

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"

if [[ -d "$SCRIPT_DIR/bin" && -d "$SCRIPT_DIR/models/tinyasr" ]]; then
  # Release archive layout: install.sh next to bin/, models/.
  ROOT_DIR="$SCRIPT_DIR"
fi

BIN_SRC="$ROOT_DIR/bin/$APP_NAME"
MODEL_SRC="$ROOT_DIR/models/tinyasr"
MODELS=(silero_vad.onnx tinylid.bin)
# The speech models are downloaded, only those for the user's languages.
MODEL_LIST="$ROOT_DIR/models.txt"
[[ -f "$MODEL_LIST" ]] || MODEL_LIST="$SCRIPT_DIR/models.txt"
MODEL_URL=https://huggingface.co/TelegramMessenger/TinyASR/resolve/0b8ad96c026b90e3d47e20fa2b3d7b0c87a68239/models
MODEL_DIR="$INSTALL_DIR/models/tinyasr"

need_cmd() {
  if ! command -v "$1" >/dev/null 2>&1; then
    echo "error: required command not found: $1" >&2
    exit 1
  fi
}

check_access() {
  local path="$1" mode="$2" desc="$3"
  if [[ ! -e "$path" ]]; then
    echo "error: missing $desc: $path" >&2
    exit 1
  fi
  if [[ "$mode" == "read" && ! -r "$path" ]]; then
    echo "error: cannot read $desc: $path" >&2
    exit 1
  fi
  if [[ "$mode" == "write" && ! -w "$path" ]]; then
    echo "error: cannot write $desc: $path" >&2
    exit 1
  fi
}

list_models() { grep -v '^#' "$MODEL_LIST"; }
is_language() { list_models | cut -d' ' -f3- | tr ' ' '\n' | grep -qxF -- "$1"; }

# A locale (pt_BR.UTF-8) or Steam's name of a language as the code of a model, if there is one.
language_code() {
  local code
  case "$1" in
    english) code=en ;; russian) code=ru ;; ukrainian) code=uk ;; german) code=de ;; french) code=fr ;;
    italian) code=it ;; spanish | latam) code=es ;; portuguese | brazilian) code=pt ;; polish) code=pl ;;
    czech) code=cs ;; hungarian) code=hu ;; finnish) code=fi ;; swedish) code=sv ;; danish) code=da ;;
    norwegian | nb*) code=no ;; nn*) code=no-Nynorsk ;; ckb*) code=ku-Sorani ;; ku*) code=ku-Kurmanji ;; dutch) code=nl ;; romanian) code=ro ;; bulgarian) code=bg ;; greek) code=el ;;
    turkish) code=tr ;; arabic) code=ar ;; thai) code=th ;; vietnamese) code=vi ;; indonesian) code=id ;;
    malay) code=ms ;; japanese) code=ja ;; koreana) code=ko ;; schinese) code=zh ;; tchinese | zh_TW* | zh_HK*) code=zh-Hant ;;
    sr*@latin) code=sr_latn ;; *) code="${1%%[_.@]*}" ;;
  esac
  if is_language "$code"; then echo "$code"; fi
}

# The languages Steam, the Desktop and the system are set to, and English.
detect_languages() {
  local name code found=()
  while read -r name; do
    code="$(language_code "$name")"
    [[ -n "$code" && "$code" != en && " ${found[*]} " != *" $code "* ]] && found+=("$code")
  done < <(
    sed -nE 's/^[[:space:]]*"language"[[:space:]]+"([a-z]+)".*/\1/p' "$HOME/.steam/registry.vdf" 2>/dev/null || true
    sed -nE 's/^(LANG|LANGUAGE)=//p' "$HOME/.config/plasma-localerc" /etc/locale.conf 2>/dev/null | tr -d '"' | tr ':' '\n' || true
    echo "${LANG:-}"
  )
  found+=(en)
  (IFS=,; echo "${found[*]}")
}

# The models for languages, without one that is not needed: of several with a language, the one with the most of them.
choose_models() {
  list_models | awk -v wanted="$1" '
    BEGIN { n = split(wanted, w, ",") }
    { file[NR] = $2; for (i = 3; i <= NF; i++) has[NR, $i] = 1; for (l = 1; l <= n; l++) score[NR] += has[NR, w[l]] }
    END {
      for (l = 1; l <= n; l++) {
        best = 0
        for (m = 1; m <= NR; m++) if (has[m, w[l]] && (!best || score[m] > score[best])) best = m
        if (!seen[best]++) print file[best]
      }
    }'
}

need_cmd systemctl
need_cmd pw-record
need_cmd wpctl

check_access /dev/uinput write /dev/uinput
check_access /dev/input/by-path/platform-gpio-keys-event read "aux/side button input device"

if [[ -d "$ROOT_DIR/.git" && -d "$ROOT_DIR/native" ]]; then
  echo "Building from source..."
  make -C "$ROOT_DIR/native" clean
  make -C "$ROOT_DIR/native"
  BIN_SRC="$ROOT_DIR/native/$APP_NAME"
elif [[ ! -x "$BIN_SRC" ]]; then
  if [[ -d "$ROOT_DIR/native" ]]; then
    echo "Binary not found at $BIN_SRC; building from source..."
    make -C "$ROOT_DIR/native" clean
    make -C "$ROOT_DIR/native"
    BIN_SRC="$ROOT_DIR/native/$APP_NAME"
  else
    echo "error: binary not found: $BIN_SRC" >&2
    exit 1
  fi
fi

for model in "${MODELS[@]}"; do
  if [[ ! -f "$MODEL_SRC/$model" ]]; then
    echo "error: model not found: $MODEL_SRC/$model" >&2
    exit 1
  fi
done

if [[ -n "${SFD_LANG:-}" ]]; then
  LANGUAGES="${SFD_LANG// /}"
elif [[ -e "$CONFIG_DIR/options" ]]; then
  LANGUAGES="$(sed -n 's/^LANGUAGES=//p' "$CONFIG_DIR/options" | tail -n 1 | tr -d '" ')"
else
  LANGUAGES="$(detect_languages)"
fi
IFS=, read -ra CODES <<< "$LANGUAGES"
[[ ${#CODES[@]} -gt 0 ]] || CODES=('')
for code in "${CODES[@]}"; do
  if ! is_language "$code"; then
    echo "error: unknown language '$code' in '$LANGUAGES'. Set SFD_LANG to one or more, such as de,en, of:" >&2
    list_models | cut -d' ' -f3- | tr ' ' '\n' | sort -u | paste -sd' ' >&2
    exit 1
  fi
done
echo "Languages: $LANGUAGES"

# Downloaded and checked before anything installed is touched.
DOWNLOADS="$(mktemp -d)"
trap 'rm -rf -- "$DOWNLOADS"' EXIT
mapfile -t SPEECH_MODELS < <(choose_models "$LANGUAGES")
for model in "${SPEECH_MODELS[@]}"; do
  sum="$(list_models | awk -v file="$model" '$2 == file { print $1 }')"
  if [[ -f "$MODEL_DIR/$model" && "$(cat "$MODEL_DIR/$model.sha256" 2>/dev/null)" == "$sum" ]]; then continue; fi
  need_cmd curl; need_cmd gunzip; need_cmd sha256sum
  echo "Downloading the speech model $model..."
  curl --fail --show-error --location --retry 3 --connect-timeout 20 --progress-bar "$MODEL_URL/$model.gz" --output "$DOWNLOADS/$model.gz"
  echo "$sum  $DOWNLOADS/$model.gz" | sha256sum --check --quiet
  gunzip "$DOWNLOADS/$model.gz"
  echo "$sum" > "$DOWNLOADS/$model.sha256"
done

systemctl --user stop "$SERVICE_NAME" >/dev/null 2>&1 || true

mkdir -p "$INSTALL_DIR/bin" "$INSTALL_DIR/models/tinyasr" "$SERVICE_DIR" "$CONFIG_DIR"
install -m 0755 "$BIN_SRC" "$INSTALL_DIR/bin/$APP_NAME"
# Left by versions that used Whisper.
rm -rf "$INSTALL_DIR/lib/whisper" "$INSTALL_DIR/models/whisper"
for model in "${MODELS[@]}"; do install -m 0644 "$MODEL_SRC/$model" "$MODEL_DIR/$model"; done
for file in "$DOWNLOADS"/*; do if [[ -f "$file" ]]; then install -m 0644 "$file" "$MODEL_DIR/"; fi; done
for file in "$MODEL_DIR"/*.tzf; do
  if [[ " ${SPEECH_MODELS[*]} " != *" ${file##*/} "* ]]; then rm -f -- "$file" "$file.sha256"; fi
done
[[ -e "$CONFIG_DIR/dictionary.txt" ]] || install -m 0644 "$ROOT_DIR/dictionary.txt" "$CONFIG_DIR/dictionary.txt"
if [[ -n "${SFD_LANG:-}" || ! -e "$CONFIG_DIR/options" ]]; then
  printf '# To change the languages, run the installer again with SFD_LANG=de,en for example: it gets their models.\n# Several are told apart for each phrase.\nLANGUAGES=%s\n' "$LANGUAGES" > "$CONFIG_DIR/options.new"
  # The other options stay as they are.
  { grep -s '^OPTIONS=' "$CONFIG_DIR/options" || printf '# More options, such as --no-live-text: see --help\nOPTIONS=\n'; } >> "$CONFIG_DIR/options.new"
  mv "$CONFIG_DIR/options.new" "$CONFIG_DIR/options"
fi
if [[ -f "$ROOT_DIR/README.md" ]]; then
  install -m 0644 "$ROOT_DIR/README.md" "$INSTALL_DIR/README.md"
fi
install -m 0644 "$ROOT_DIR/LICENSE" "$INSTALL_DIR/LICENSE"
cp -a "$ROOT_DIR/third_party/." "$INSTALL_DIR/third_party/"
cat > "$SERVICE_PATH" <<EOF_SERVICE
[Unit]
Description=Steam Frame Dictation
Documentation=file:$INSTALL_DIR/README.md
After=pipewire.service pipewire-pulse.service

[Service]
Type=simple
EnvironmentFile=$CONFIG_DIR/options
ExecStart=$INSTALL_DIR/bin/$APP_NAME --asr-model $MODEL_DIR --vad-model $MODEL_DIR/silero_vad.onnx --lid-model $MODEL_DIR/tinylid.bin --lang \${LANGUAGES} --dictionary $CONFIG_DIR/dictionary.txt --quiet \$OPTIONS
Restart=on-failure
RestartSec=2

[Install]
WantedBy=default.target
EOF_SERVICE

systemctl --user daemon-reload
systemctl --user enable --now "$SERVICE_NAME"

VERSION="$($INSTALL_DIR/bin/$APP_NAME --version 2>/dev/null || true)"
echo "Installed $VERSION"
echo "Service: $SERVICE_NAME"
echo "Install dir: $INSTALL_DIR"
echo "Settings: $CONFIG_DIR ($(grep -E '^LANGUAGES=' "$CONFIG_DIR/options"))"
echo
systemctl --user --no-pager --full status "$SERVICE_NAME" | sed -n '1,18p'
