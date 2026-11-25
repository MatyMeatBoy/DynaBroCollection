#!/bin/sh
# Stand-in for a game binary in the diagnostic runner tests. The test copies it
# under the variant names; the name and environment select the behaviour.
name=${0##*/}
if [ "${1:-}" = --build-info ]; then
    case $name in *Wrong*) exit 126 ;; esac
    echo "fake $name"; exit 0
fi
frames=0; uncapped=paced
while [ $# -gt 0 ]; do
    case $1 in
        --measure-runtime) frames=$2; shift ;;
        --runtime-uncapped) uncapped=uncapped ;;
    esac
    shift
done
vsync=1
[ -n "${GENESIS_NO_VSYNC:-}" ] && vsync=0
state=1111111111111111
fps=40.000
echo "[VIDEO] renderer name=opengles2 vsync=$vsync"
echo "[evidence] build exe=abc rom=def"
echo "[DB1-TITLE-ART] background_us=1 logo_us=1 ready=1"
env | grep -E '^(GENESIS_|DYNA_)' | sort | sed 's/^/[fake-env] /'
if [ -f "$GENESIS_USER_DIR/settings.ini" ]; then sed 's/^/[fake-ini] /' "$GENESIS_USER_DIR/settings.ini"; fi
case $name in
    *PGO) echo "input_script line 1: ASSERT_RAM8 failed"; exit 3 ;;
    *Candidate)
        fps=44.000
        [ "${FAKE_HANG:-0}" = 1 ] && exec sleep 600
        [ "${FAKE_FLOOD:-0}" = 1 ] && while :; do printf '%01000d\n' 0; done
        [ "${DYNA_DB1_RAM_POLL_BATCHES:-0}" = 0 ] && fps=42.000
        [ "${FAKE_DIVERGE:-0}" = 1 ] && state=2222222222222222 ;;
esac
[ -n "${GENESIS_SCREENSHOT_AT_EXIT:-}" ] && echo image >"$GENESIS_SCREENSHOT_AT_EXIT"
echo "GENESISRECOMP_BENCHMARK {\"game\":\"fake\",\"frames\":$frames,\"fps\":$fps,\"state_fnv1a64\":\"$state\",\"audio_state_fnv1a64\":\"3333333333333333\",\"workload_scope\":\"$uncapped-runtime\",\"complete\":true}"
