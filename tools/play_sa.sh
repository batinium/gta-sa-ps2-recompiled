#!/bin/zsh
# Start the SA recomp windowed for manual testing.
#   tools/play_sa.sh            run the latest LTO build (build/sa_lto/sa)
#   tools/play_sa.sh --build    rebuild LTO first (slow, ~minutes), then run
#   tools/play_sa.sh --quick    use the quick build (build/sa/sa) instead (slow loading)
# Env passthrough: SA_KEYMAP=legacy for the PS2 key layout, SA_TRAINER=0 to disable the trainer.
# Keys: F5 trainer, F2 settings. Windowed, intro movies skipped. Local copy lives in build/play (gitignored).
set -e
cd "${0:A:h}/.."
ROOT=$PWD
BUILD=build/sa_lto
[[ "$1" == "--quick" ]] && BUILD=build/sa
if [[ "$1" == "--build" ]]; then
  SA_BUILD_DIR=$ROOT/build/sa_lto python3 tools/build.py --game sa --generated generated-sa --opt lto
fi
ISO=${SA_ISO:-$ROOT/build/iso/sa_usa_v103.iso}
[[ -f $ISO ]] || { echo "ISO not found: $ISO (set SA_ISO)"; exit 1; }
[[ -x $BUILD/sa ]] || { echo "no binary at $BUILD/sa: run with --build"; exit 1; }
PLAY=$ROOT/build/play
mkdir -p $PLAY/data
# fresh copy of the binary each launch (re-signed so macOS allows the copy)
cp $BUILD/sa $PLAY/sa_play && codesign -s - -f $PLAY/sa_play 2>/dev/null
# keep saves/settings in build/play/data across runs; seed it once from the build's data dir
if [[ -d build/sa/data && -z "$(ls -A $PLAY/data 2>/dev/null)" ]]; then cp -R build/sa/data/. $PLAY/data/; fi
cd $PLAY
echo "SA recomp: F5 trainer, F2 settings. Log: $PLAY/play.log"
SA_FULLSCREEN=${SA_FULLSCREEN:-0} SA_SKIP_MOVIES=${SA_SKIP_MOVIES:-1} SA_DATA_DIR=$PLAY/data \
  ./sa_play $ISO 2>&1 | tee $PLAY/play.log
