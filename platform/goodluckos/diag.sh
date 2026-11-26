#!/bin/sh
# Unattended diagnostic matrix for DynaBroCollection on GoodLuckOS.
# One Puppy entry, no buttons. The plan comes from diag.cases (see its header).
# Results go to debug/device/total-NNN on the HOME card after every leg.
#
# Test/lab overrides: DIAG_CASES DIAG_OUT DIAG_TMP DIAG_SYSFS DIAG_PROC
# DIAG_BUDGET_S DIAG_MAX_FRAMES DIAG_TIMEOUT_S DIAG_STALL_S DIAG_COOLDOWN_S
# DIAG_MIN_FREE_KB DIAG_SCREEN=0
set -u
set -f

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sysfs=${DIAG_SYSFS:-/sys}
procfs=${DIAG_PROC:-/proc}
cases=${DIAG_CASES:-$here/diag.cases}
out_root=${DIAG_OUT:-$here/debug/device}
tapes_dir=${DIAG_TAPES:-$here/debug/diag}
screen_bin=$here/DynaDiagScreen
TAB=$(printf '\t')

uptime_s() {
    if read -r _up _rest 2>/dev/null <"$procfs/uptime"; then
        printf '%s\n' "${_up%%.*}"
    else
        date +%s
    fi
}

mkdir -p "$out_root" || exit 1
tmp_base=${DIAG_TMP:-}
if [ -z "$tmp_base" ]; then
    if [ -d /dev/shm ] && [ -w /dev/shm ]; then tmp_base=/dev/shm; else tmp_base=/tmp; fi
fi
work=$tmp_base/dyna-diag
# A second launch while one is running must not share the working directory.
if [ -d "$work" ] && [ -r "$work/pid" ] && kill -0 "$(cat "$work/pid")" 2>/dev/null; then
    printf 'A diagnostic run is already active\n' >&2
    exit 6
fi
rm -rf "$work"
mkdir -p "$work" || exit 1
printf '%s\n' "$$" >"$work/pid"

# The clock starts in 1970 on this console, so sessions are numbered.
n=1
while :; do
    id=$n
    while [ "${#id}" -lt 3 ]; do id=0$id; done
    session=$out_root/total-$id
    mkdir "$session" 2>/dev/null && break
    n=$((n + 1))
    [ "$n" -gt 999 ] && exit 1
done
mkdir "$session/legs"
exec >"$session/runner.log" 2>&1
start_s=$(uptime_s)

say() { printf '[diag +%ss] %s\n' "$(($(uptime_s) - start_s))" "$*"; }

# ------------------------------------------------------------ cases file ----
budget_s=3300
cooldown_s=2
cool_temp_mc=70000
cool_max_s=60
min_timeout_s=90
timeout_fps=12
stall_s=90
min_free_kb=30720
min_battery=7
log_limit_kb=6144
est_ms=26
leg_overhead_s=8

: >"$work/variants"; : >"$work/tapes"; : >"$work/opts"; : >"$work/plan"; : >"$work/directives"
if [ ! -r "$cases" ]; then
    say "Missing cases file $cases"
    printf 'state=ABORTED\nreason=missing cases file\n' >"$session/SUMMARY.txt"
    sync
    exit 2
fi
cp "$cases" "$session/diag.cases"
tr -d '\r' <"$cases" >"$work/cases"

while read -r kind a b c d e rest || [ -n "${kind:-}" ]; do
    case ${kind:-} in
        ''|\#*) ;;
        set)
            case $a in
                budget_s|cooldown_s|cool_temp_mc|cool_max_s|min_timeout_s|timeout_fps|stall_s|min_free_kb|min_battery|log_limit_kb|est_ms|leg_overhead_s)
                    case $b in ''|*[!0-9]*) say "Ignoring non-numeric set $a $b" ;; *) eval "$a=\$b" ;; esac ;;
                *) say "Ignoring unknown setting $a" ;;
            esac ;;
        variant) printf '%s %s %s %s %s\n' "$a" "$b" "$c" "$d" "$e $rest" >>"$work/variants" ;;
        tape) printf '%s %s %s %s %s\n' "$a" "$b" "$c" "$d" "${e:-0}" >>"$work/tapes" ;;
        section) printf '%s %s %s %s\n' "$a" "$b" "$c" "$d" >>"$work/sections" ;;
        opt) printf '%s %s %s %s\n' "$a" "$b" "$c" "$d" >>"$work/opts" ;;
        ab|loo|solo) printf '%s %s %s %s %s %s\n' "$kind" "$a" "$b" "$c" "$d" "$e $rest" >>"$work/directives" ;;
        *) say "Ignoring unknown line kind $kind" ;;
    esac
done <"$work/cases"
budget_s=${DIAG_BUDGET_S:-$budget_s}
cooldown_s=${DIAG_COOLDOWN_S:-$cooldown_s}
stall_s=${DIAG_STALL_S:-$stall_s}
min_free_kb=${DIAG_MIN_FREE_KB:-$min_free_kb}

tape_line() { grep "^$1 " "$work/tapes" | head -n 1; }

opt_names() { # game
    while read -r name games _on _off; do
        case $games in *"$1"*) printf '%s\n' "$name" ;; esac
    done <"$work/opts"
}

reverse_words() {
    _r=
    for _w in "$@"; do _r="$_w $_r"; done
    printf '%s\n' "$_r"
}

# plan: group tape spec
add_leg() { printf '%s %s %s\n' "$1" "$2" "$3" >>"$work/plan"; }

while read -r kind group tape x y rest; do
    line=$(tape_line "$tape")
    if [ -z "$line" ]; then say "Plan group $group uses unknown tape $tape"; continue; fi
    set -- $line
    game=$2
    case $kind in
        ab) # ab group tape order specA specB ...
            order=$x
            specs="$y $rest"
            case $order in
                once) list=$specs ;;
                mirror) list="$specs $(reverse_words $specs)" ;;
                reverse) list=$(reverse_words $specs) ;;
                abab) list="$specs $specs" ;;
                *) say "Unknown order $order in group $group"; continue ;;
            esac
            for spec in $list; do add_leg "$group" "$tape" "$spec"; done ;;
        loo|solo) # loo group tape variant fwd|rev [extra,tokens]
            variant=$x
            extra=
            for t in $rest; do extra="$extra,$t"; done
            names=$(opt_names "$game")
            if [ -z "$names" ]; then say "No opt lines for game $game, group $group is empty"; continue; fi
            [ "$y" = rev ] && names=$(reverse_words $names)
            if [ "$kind" = loo ]; then base_opts=on; key=without; else base_opts=off; key=only; fi
            add_leg "$group" "$tape" "$variant,@opts=$base_opts$extra"
            for name in $names; do add_leg "$group" "$tape" "$variant,@$key=$name$extra"; done
            add_leg "$group" "$tape" "$variant,@opts=$base_opts$extra" ;;
    esac
done <"$work/directives"

total=0
: >"$session/plan.tsv"
while read -r group tape spec; do
    total=$((total + 1))
    printf '%s\t%s\t%s\t%s\n' "$total" "$group" "$tape" "$spec" >>"$session/plan.tsv"
done <"$work/plan"
cp "$work/tapes" "$session/tapes.txt"
cp "$work/opts" "$session/opts.txt"
[ -f "$work/sections" ] && cp "$work/sections" "$session/sections.txt"

# ------------------------------------------------------------- sensors -------
read_value() { # file
    if [ -r "$1" ] && read -r _v _x 2>/dev/null <"$1"; then printf '%s\n' "$_v"; else printf '%s\n' -; fi
}
temp_now() { read_value "$sysfs/class/thermal/thermal_zone0/temp"; }
policy=$sysfs/devices/system/cpu/cpufreq/policy0
[ -d "$policy" ] || policy=$sysfs/devices/system/cpu/cpu0/cpufreq
freq_now() { read_value "$policy/scaling_cur_freq"; }
mem_now() {
    while read -r _k _v _u; do
        if [ "$_k" = MemAvailable: ]; then printf '%s\n' "$_v"; return; fi
    done 2>/dev/null <"$procfs/meminfo"
    printf '%s\n' -
}
battery_dir=
set +f
for dir in "$sysfs"/class/power_supply/*; do
    [ -r "$dir/capacity" ] && battery_dir=$dir
done
set -f
battery_now() { if [ -n "$battery_dir" ]; then read_value "$battery_dir/capacity"; else echo -; fi; }
battery_state() { if [ -n "$battery_dir" ]; then read_value "$battery_dir/status"; else echo -; fi; }
free_kb() { df -Pk "$session" 2>/dev/null | awk 'NR==2 {print $4}'; }
number() { case $1 in ''|*[!0-9]*) return 1 ;; esac; return 0; }

original_governor=$(read_value "$policy/scaling_governor")
set_governor() {
    set +f
    _ok=1
    _any=0
    for _g in "$sysfs"/devices/system/cpu/cpufreq/policy*/scaling_governor "$sysfs"/devices/system/cpu/cpu0/cpufreq/scaling_governor; do
        [ -e "$_g" ] || continue
        _any=1
        if [ -w "$_g" ]; then (printf '%s\n' "$1" >"$_g") 2>/dev/null; fi
        [ "$(read_value "$_g")" = "$1" ] || _ok=0
    done
    set -f
    [ "$_any" = 1 ] && [ "$_ok" = 1 ]
}
restore_governor() {
    [ "$original_governor" = - ] && return 0
    [ "$(read_value "$policy/scaling_governor")" = "$original_governor" ] && return 0
    set_governor "$original_governor" || say "WARNING: could not restore governor $original_governor"
}

hash_file() {
    if command -v sha256sum >/dev/null 2>&1; then _h=$(sha256sum "$1" 2>/dev/null)
    elif command -v md5sum >/dev/null 2>&1; then _h=$(md5sum "$1" 2>/dev/null)
    else _h=$(cksum "$1" 2>/dev/null); fi
    _h=${_h%% *}
    if [ -n "$_h" ]; then printf '%.16s\n' "$_h"; else echo -; fi
}

screen() { # color seconds lines...
    [ "${DIAG_SCREEN:-1}" = 1 ] && [ -x "$screen_bin" ] || return 0
    SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}" "$screen_bin" "$@" >>"$work/screen.log" 2>&1 &
    _sp=$!
    _limit=$(($2 + 15))
    while kill -0 "$_sp" 2>/dev/null && [ "$_limit" -gt 0 ]; do sleep 1; _limit=$((_limit - 1)); done
    if kill -0 "$_sp" 2>/dev/null; then
        kill -9 "$_sp" 2>/dev/null
        say "Status screen did not exit and was killed"
        return 0
    fi
    wait "$_sp" 2>/dev/null
}

# ------------------------------------------------------------- metadata ------
{
    printf 'format=1\n'
    printf 'budget_s=%s\n' "$budget_s"
    printf 'legs_planned=%s\n' "$total"
    printf 'governor_original=%s\n' "$original_governor"
    printf 'governors_available=%s\n' "$(cat "$policy/scaling_available_governors" 2>/dev/null)"
    printf 'max_frames_override=%s\n' "${DIAG_MAX_FRAMES:-}"
    printf 'battery_start=%s %s\n' "$(battery_now)" "$(battery_state)"
    printf 'temp_start=%s\n' "$(temp_now)"
    printf 'free_kb_start=%s\n' "$(free_kb)"
    printf 'tmp=%s\n' "$tmp_base"
    printf 'user=%s\n' "$(id -un 2>/dev/null)"
    printf 'cases_hash=%s\n' "$(hash_file "$cases")"
    uname -srm 2>/dev/null
} >"$session/meta.txt"
if [ -r "$here/debug/collect.sh" ]; then
    DYNA_R36S_PROFILE_DIR="$work" sh "$here/debug/collect.sh" "$session/system" >/dev/null 2>&1 || true
fi

printf 'seq\tgroup\ttape\tgame\tframes\tvariant\tbinary\tspec\tsettings\tstatus\trc\twall_s\tfps\tstate_hash\taudio_hash\timage_hash\tcheck\ttemp_before\ttemp_after\ttemp_max\tfreq_before\tfreq_after\tfreq_min\tmem_before\tmem_after\tmem_min\tvsync\ttitle_ready\tgovernor\tbattery\n' >"$session/results.tsv"

done_ok=0
done_bad=0
done_skip=0
seq=0
state=RUNNING
reason=-

write_summary() {
    {
        printf 'DynaBroCollection - diagnostico total\n'
        printf 'state=%s\n' "$state"
        printf 'reason=%s\n' "$reason"
        printf 'session=total-%s\n' "$id"
        printf 'legs planned=%s processed=%s ok=%s failed=%s skipped=%s\n' "$total" "$((done_ok + done_bad + done_skip))" "$done_ok" "$done_bad" "$done_skip"
        printf 'elapsed_s=%s budget_s=%s\n' "$(($(uptime_s) - start_s))" "$budget_s"
        printf '\nseq status check fps variant tape group spec\n'
        awk -F '\t' 'NR>1 {printf "%s %s %s %s %s %s %s %s\n", $1, $10, $17, $13, $6, $3, $2, $8}' "$session/results.tsv"
    } >"$session/SUMMARY.new"
    mv -f "$session/SUMMARY.new" "$session/SUMMARY.txt"
    cp "$session/SUMMARY.txt" "$out_root/DIAG-SUMMARY.new" 2>/dev/null &&
        mv -f "$out_root/DIAG-SUMMARY.new" "$out_root/DIAG-SUMMARY.txt"
    sync
}

child=
finish() {
    trap - EXIT INT TERM HUP
    if [ -n "$child" ]; then kill -9 "$child" 2>/dev/null; fi
    restore_governor
    if [ "$state" = RUNNING ]; then state=ABORTED; reason=${1:-interrupted}; fi
    printf 'governor_end=%s\ntemp_end=%s\nbattery_end=%s %s\nstate=%s\n' \
        "$(read_value "$policy/scaling_governor")" "$(temp_now)" "$(battery_now)" "$(battery_state)" "$state" >>"$session/meta.txt"
    write_summary
    cp "$session/runner.log" "$out_root/DIAG-runner-last.log" 2>/dev/null
    sync
    rm -rf "$work"
}
trap 'finish exit' EXIT
trap 'finish signal; exit 130' INT TERM HUP

# ------------------------------------------------------------ leg helpers ----
opt_line() { grep "^$1 " "$work/opts" | head -n 1; }

emit_tokens() { # comma separated list -> envfile
    [ "$1" = - ] && return 0
    _ifs=$IFS; IFS=,
    set -- $1
    IFS=$_ifs
    for _t in "$@"; do printf '%s\n' "$_t" >>"$work/tokens"; done
}

# Builds $work/tokens for a spec: opt settings first, explicit tokens last.
resolve_tokens() { # spec game
    : >"$work/tokens"; : >"$work/explicit"
    unresolved=
    _game=$2
    _ifs=$IFS; IFS=,
    set -- $1
    IFS=$_ifs
    variant_choice=$1
    shift
    opts_mode=
    opts_name=
    for _t in "$@"; do
        case $_t in
            @opts=*) opts_mode=${_t#@opts=} ;;
            @without=*) opts_mode=without; opts_name=${_t#@without=} ;;
            @only=*) opts_mode=only; opts_name=${_t#@only=} ;;
            *) printf '%s\n' "$_t" >>"$work/explicit" ;;
        esac
    done
    if [ -n "$opts_name" ] && [ -z "$(opt_line "$opts_name")" ]; then unresolved=$opts_name; fi
    if [ -n "$opts_mode" ] && [ "$opts_mode" != none ]; then
        while read -r _name _games _on _off; do
            case $_games in *"$_game"*) ;; *) continue ;; esac
            case $opts_mode in
                on) emit_tokens "$_on" ;;
                off) emit_tokens "$_off" ;;
                without) if [ "$_name" = "$opts_name" ]; then emit_tokens "$_off"; else emit_tokens "$_on"; fi ;;
                only) if [ "$_name" = "$opts_name" ]; then emit_tokens "$_on"; else emit_tokens "$_off"; fi ;;
                *) unresolved=@opts=$opts_mode ;;
            esac
        done <"$work/opts"
    fi
    cat "$work/explicit" >>"$work/tokens"
    # The last assignment of a key wins; sorted output identifies a configuration.
    awk '{ i = index($0, "="); k = i ? substr($0, 1, i - 1) : $0; v[k] = $0 } END { for (k in v) print v[k] }' \
        "$work/tokens" | sort >"$work/effective"
}

resolve_binary() { # alternatives game
    binary=
    variant=
    _game=$2
    _ifs=$IFS; IFS='|'
    set -- $1
    IFS=$_ifs
    variant=$1
    for _alt in "$@"; do
        _line=$(grep "^$_alt " "$work/variants" | head -n 1)
        [ -n "$_line" ] || continue
        set -- $_line
        shift
        for _pattern in "$@"; do
            case $_pattern in
                *'{g}'*) _file=${_pattern%%\{g\}*}$_game${_pattern#*\{g\}} ;;
                *) _file=$_pattern ;;
            esac
            if [ -f "$here/$_file" ]; then binary=$_file; variant=$_alt; return 0; fi
        done
    done
    return 1
}

bin_hash() { # name -> cached
    if [ ! -f "$work/hash-$1" ]; then hash_file "$here/$1" >"$work/hash-$1"; printf '%s %s\n' "$1" "$(cat "$work/hash-$1")" >>"$session/binaries.txt"; fi
    cat "$work/hash-$1"
}

bench_field() { # name line
    case $2 in
        *"\"$1\":"*) ;;
        *) printf '%s\n' -; return ;;
    esac
    _v=${2#*\"$1\":}
    _v=${_v%%,*}
    _v=${_v%\}}
    _v=${_v#\"}
    printf '%s\n' "${_v%\"}"
}

record() { # writes one results row from the leg variables
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$seq" "$group" "$tape" "$game" "$frames" "$variant" "${binary:--}" "$spec" "$settings" "$status" "$rc" "$wall" "$fps" \
        "$state_hash" "$audio_hash" "$image_hash" "$check" "$temp_before" "$temp_after" "$temp_max" "$freq_before" "$freq_after" \
        "$freq_min" "$mem_before" "$mem_after" "$mem_min" "$vsync_eff" "$title_ready" "$governor_eff" "$(battery_now)" >>"$session/results.tsv"
    case $status in
        ok) done_ok=$((done_ok + 1)) ;;
        skipped_*) done_skip=$((done_skip + 1)) ;;
        *) done_bad=$((done_bad + 1)) ;;
    esac
    say "leg $seq/$total $group $tape $spec -> $status check=$check fps=$fps"
    write_summary
}

trim_log() { # file
    _size=$(wc -c <"$1")
    [ "$_size" -le 786432 ] && return 0
    { head -c 262144 "$1"; printf '\n[diag] log trimmed from %s bytes\n' "$_size"; tail -c 393216 "$1"; } >"$1.trim"
    mv -f "$1.trim" "$1"
}

run_leg() {
    temp_after=-; temp_max=-; freq_after=-; freq_min=-; mem_after=-; mem_min=-
    status=-; rc=-; wall=-; fps=-; state_hash=-; audio_hash=-; image_hash=-; check=-
    vsync_eff=-; title_ready=-; governor_eff=-; binary=; settings=-
    temp_before=$(temp_now); freq_before=$(freq_now); mem_before=$(mem_now)

    line=$(tape_line "$tape")
    set -- $line
    game=$2; script=$3; frames=$4; hash_every=${5:-0}
    if [ -n "${DIAG_MAX_FRAMES:-}" ] && [ "$frames" -gt "$DIAG_MAX_FRAMES" ]; then
        frames=$DIAG_MAX_FRAMES
        if [ "$hash_every" -gt 0 ] && [ "$hash_every" -ge "$frames" ]; then hash_every=$((frames / 3 + 1)); fi
    fi
    resolve_tokens "$spec" "$game"
    settings=$(tr '\n' ';' <"$work/effective")
    [ -n "$settings" ] || settings=-

    if ! resolve_binary "$variant_choice" "$game"; then status=skipped_absent; record; return; fi
    if [ -n "$unresolved" ]; then status=skipped_unknown_opt; record; return; fi
    if [ ! -r "$here/roms/db$game.md" ]; then status=skipped_no_rom; record; return; fi
    if [ "$script" != - ] && [ ! -r "$tapes_dir/$script" ]; then status=skipped_no_tape; record; return; fi
    binary_hash=$(bin_hash "$binary")
    if [ ! -f "$work/probe-$binary" ]; then
        # A binary that cannot even report its build is skipped everywhere.
        (cd "$here" && "./$binary" --build-info) >"$work/probe-$binary" 2>&1 &
        _pp=$!
        _t=20
        while kill -0 "$_pp" 2>/dev/null && [ "$_t" -gt 0 ]; do sleep 1; _t=$((_t - 1)); done
        kill -9 "$_pp" 2>/dev/null
        if wait "$_pp" 2>/dev/null; then :; else : >"$work/broken-$binary"; cp "$work/probe-$binary" "$session/probe-$binary.log"; fi
    fi
    if [ -f "$work/broken-$binary" ]; then status=skipped_broken_binary; record; return; fi

    # Two failures of one binary and configuration end its repeats.
    config_key="$binary|$binary_hash|$game|$script|$frames|$settings"
    if [ -f "$work/failed" ] && grep -qxF "$config_key" "$work/failed"; then status=skipped_failed_before; record; return; fi

    # Harness settings.
    vsync=0; pace=paced; governor=; freq_ini=; audio=; cpus=; profile_at=ram; replay=; trace=full; english=1; raster=
    : >"$work/env"; : >"$work/ini"
    bad_token=
    while read -r token; do
        key=${token%%=*}; value=${token#*=}
        case $token in
            @vsync=*) vsync=$value ;;
            @pace=*) pace=$value ;;
            @gov=*) governor=$value ;;
            @freq=*) freq_ini=$value ;;
            @audio=*) audio=$value ;;
            @cpus=*) cpus=$value ;;
            @profile=*) profile_at=$value ;;
            @replay=*) replay=$value ;;
            @trace=*) trace=$value ;;
            @english=*) english=$value ;;
            @raster=*) raster=$value ;;
            @ini.*.*=*) _k=${key#@ini.}; printf '%s %s %s\n' "${_k%%.*}" "${_k#*.}" "$value" >>"$work/ini" ;;
            @*) bad_token=$token ;;
            [A-Za-z_]*=*) printf '%s\n' "$token" >>"$work/env" ;;
            *) bad_token=$token ;;
        esac
    done <"$work/effective"
    if [ -n "$bad_token" ]; then say "Unknown token $bad_token"; status=skipped_bad_token; record; return; fi

    # Budget. The estimate uses the last measured speed of the same tape.
    ms=$est_ms
    [ -f "$work/ms-$tape" ] && ms=$(cat "$work/ms-$tape")
    estimate=$((frames * ms / 1000 + leg_overhead_s))
    elapsed=$(($(uptime_s) - start_s))
    if [ $((elapsed + estimate)) -gt "$budget_s" ]; then status=skipped_budget; record; return; fi
    avail=$(free_kb)
    if number "$avail" && [ "$avail" -lt "$min_free_kb" ]; then status=skipped_space; record; return; fi
    level=$(battery_now)
    if number "$level" && [ "$level" -lt "$min_battery" ] && [ "$(battery_state)" = Discharging ]; then
        status=skipped_battery; record; return
    fi
    if [ -n "$cpus" ] && ! command -v taskset >/dev/null 2>&1; then status=skipped_no_taskset; record; return; fi

    screen blue 1 "DIAG $seq/$total" "NO TOCAR" "MAX $(((budget_s - elapsed + 59) / 60)) MIN"

    # Let a hot chip settle so a leg does not inherit the previous one's heat.
    sleep "$cooldown_s"
    waited=0
    while [ "$waited" -lt "$cool_max_s" ]; do
        t=$(temp_now)
        number "$t" && [ "$t" -gt "$cool_temp_mc" ] || break
        sleep 5; waited=$((waited + 5))
    done

    if [ -n "$governor" ]; then
        if ! set_governor "$governor"; then
            restore_governor
            governor_eff=$(read_value "$policy/scaling_governor")
            status=skipped_governor; record; return
        fi
    fi
    governor_eff=$(read_value "$policy/scaling_governor")

    leg_id=$seq
    while [ "${#leg_id}" -lt 3 ]; do leg_id=0$leg_id; done
    leg_dir=$session/legs/$leg_id-$group-$tape-$variant
    run=$work/run
    rm -rf "$run"; mkdir -p "$run"
    if [ "$profile_at" = sd ]; then profile=$session/profile-$leg_id; else profile=$run/profile; fi
    mkdir -p "$profile"
    if [ "$vsync" = 1 ]; then vsync_ini=1; else vsync_ini=2; fi
    printf 'vsync = %s\n' "$vsync_ini" >"$profile/dynabrothers-video.ini"
    printf 'english = %s\n' "$english" >"$profile/dynabrothers-language.ini"
    [ -n "$freq_ini" ] && printf 'audio frequency %s\n' "$freq_ini" >>"$work/ini"
    [ -n "$replay" ] && printf 'mods.diagnostics enabled %s\n' "$replay" >>"$work/ini"
    if [ -s "$work/ini" ]; then
        sort "$work/ini" | awk '$1 != s { s = $1; print "[" s "]" } { print $2 " = " $3 }' >"$profile/settings.ini"
    fi

    set -- --measure-runtime "$frames"
    [ "$pace" = uncapped ] && set -- "$@" --runtime-uncapped
    [ "$script" != - ] && set -- "$@" --input-script "$tapes_dir/$script"
    [ "$hash_every" -gt 0 ] && set -- "$@" --hash-frames "$hash_every"

    temp_before=$(temp_now); freq_before=$(freq_now); mem_before=$(mem_now)
    cat "$policy/stats/time_in_state" >"$run/freq-before.txt" 2>/dev/null
    leg_start=$(uptime_s)
    : >"$run/log"
    (
        for k in $(env | sed -n 's/^\(\(GENESIS\|DYNA\)_[A-Za-z0-9_]*\)=.*/\1/p'); do unset "$k"; done
        if [ "$trace" != off ]; then export GENESIS_HOST_TIMING_DUMP=1 GENESIS_DISPLAY_TRACE=1; fi
        if [ "$trace" = full ]; then
            export GENESIS_HOST_SWAP_TIMING=1 GENESIS_HOST_GRAPHICS_TIMING=1 GENESIS_AUDIO_BUFFER_TRACE=1
        fi
        [ -n "$raster" ] && export GENESIS_R36S_TRACE_RASTER_FRAME="$raster"
        [ -n "$audio" ] && export SDL_AUDIODRIVER="$audio"
        export GENESIS_SCREENSHOT_AT_EXIT="$run/exit.png"
        while read -r kv; do export "$kv"; done <"$work/env"
        export DYNA_R36S_PROFILE_DIR="$profile" DYNA_R36S_CONSOLE=1
        export DYNA_GOODLUCKOS_BINARY="$binary" DYNA_GOODLUCKOS_VSYNC="$vsync"
        if [ -n "$cpus" ]; then
            taskset "$cpus" sh "$here/launch.sh" "$game" "$@" >"$run/log" 2>&1 &
        else
            sh "$here/launch.sh" "$game" "$@" >"$run/log" 2>&1 &
        fi
        echo $! >"$run/pid"
        wait $!
        echo $? >"$run/rc.new"
        mv "$run/rc.new" "$run/rc"
    ) 2>>"$run/log" &
    waiter=$!

    timeout_s=$((frames / timeout_fps))
    [ "$timeout_s" -lt "$min_timeout_s" ] && timeout_s=$min_timeout_s
    timeout_s=${DIAG_TIMEOUT_S:-$timeout_s}
    waited=0; last_size=0; last_change=$leg_start; killed=; child=
    temp_max=$temp_before; freq_min=$freq_before; mem_min=$mem_before
    : >"$run/samples.tsv"
    while [ ! -f "$run/rc" ]; do
        sleep 1
        [ -z "$child" ] && [ -r "$run/pid" ] && read -r child <"$run/pid"
        waited=$((waited + 1))
        [ $((waited % 5)) -eq 0 ] || continue
        now=$(uptime_s)
        t=$(temp_now); f=$(freq_now); m=$(mem_now)
        printf '%s\t%s\t%s\t%s\n' "$((now - leg_start))" "$t" "$f" "$m" >>"$run/samples.tsv"
        number "$t" && { number "$temp_max" && [ "$t" -le "$temp_max" ] || temp_max=$t; }
        number "$f" && { number "$freq_min" && [ "$f" -ge "$freq_min" ] || freq_min=$f; }
        number "$m" && { number "$mem_min" && [ "$m" -ge "$mem_min" ] || mem_min=$m; }
        size=$(wc -c <"$run/log")
        [ "$size" -ne "$last_size" ] && { last_size=$size; last_change=$now; }
        if [ $((now - leg_start)) -ge "$timeout_s" ]; then killed=timeout
        elif [ "$size" -gt $((log_limit_kb * 1024)) ]; then killed=log_flood
        elif [ "$hash_every" -gt 0 ] && [ "$stall_s" -gt 0 ] && [ $((now - last_change)) -ge "$stall_s" ]; then killed=stall
        elif [ $((elapsed + now - leg_start)) -ge $((budget_s + 180)) ]; then killed=over_budget
        fi
        [ -n "$killed" ] && break
    done
    [ -z "$child" ] && [ -r "$run/pid" ] && read -r child <"$run/pid"
    if [ -n "$killed" ]; then
        say "Stopping leg $seq: $killed"
        [ -n "$child" ] && kill -TERM "$child" 2>/dev/null
        t=0
        while [ ! -f "$run/rc" ] && [ "$t" -lt 5 ]; do sleep 1; t=$((t + 1)); done
        [ ! -f "$run/rc" ] && [ -n "$child" ] && kill -9 "$child" 2>/dev/null
        while [ ! -f "$run/rc" ] && [ "$t" -lt 20 ]; do sleep 1; t=$((t + 1)); done
        if [ ! -f "$run/rc" ]; then killed=unkillable; fi
    fi
    if [ -f "$run/rc" ]; then wait "$waiter" 2>/dev/null; rc=$(cat "$run/rc"); child=; fi
    wall=$(($(uptime_s) - leg_start))
    temp_after=$(temp_now); freq_after=$(freq_now); mem_after=$(mem_now)
    restore_governor

    bench=$(grep '^GENESISRECOMP_BENCHMARK ' "$run/log" | tail -n 1)
    complete=-
    if [ -n "$bench" ]; then
        fps=$(bench_field fps "$bench")
        state_hash=$(bench_field state_fnv1a64 "$bench")
        audio_hash=$(bench_field audio_state_fnv1a64 "$bench")
        complete=$(bench_field complete "$bench")
    fi
    v=$(grep '\[VIDEO\] renderer name=' "$run/log" | head -n 1)
    [ -n "$v" ] && vsync_eff=${v##*vsync=}
    if grep -q '\[DB1-TITLE-ART\].*ready=1' "$run/log"; then title_ready=1
    elif grep -q '\[DB1-TITLE-ART\].*ready=0' "$run/log"; then title_ready=0; fi
    [ -f "$run/exit.png" ] && image_hash=$(hash_file "$run/exit.png")

    if [ -n "$killed" ]; then status=$killed
    elif [ "$rc" != 0 ]; then status=exit_$rc
    elif [ "$complete" != true ]; then status=incomplete
    else status=ok; fi

    # The first good leg of a route is the reference for later ones.
    if [ "$status" = ok ]; then
        ref=$work/ref-$game-$script-$frames-$pace-$english
        if [ -f "$ref" ]; then
            read -r ref_state ref_audio ref_image <"$ref"
            check=same
            [ "$image_hash" = "$ref_image" ] || check=IMAGE_DIFF
            [ "$audio_hash" = "$ref_audio" ] || check=AUDIO_DIFF
            [ "$state_hash" = "$ref_state" ] || check=STATE_DIFF
        else
            printf '%s %s %s\n' "$state_hash" "$audio_hash" "$image_hash" >"$ref"
            check=reference
        fi
        printf '%s\n' $((wall * 1000 / frames + 1)) >"$work/ms-$tape"
        flags=
        [ "$vsync_eff" != - ] && [ "$vsync_eff" != "$vsync" ] && flags=${flags}+VSYNC_MISMATCH
        [ "$title_ready" = 0 ] && flags=${flags}+TITLE_NOT_READY
        check=$check$flags
    else
        printf '%s\n' "$config_key" >>"$work/failed"
        dmesg 2>/dev/null | tail -n 40 >"$run/dmesg.txt"
    fi

    # Copy the evidence to the card outside the measured interval.
    mkdir -p "$leg_dir"
    trim_log "$run/log"
    cp "$run/log" "$leg_dir/run.log"
    cp "$run/samples.tsv" "$leg_dir/samples.tsv"
    [ -f "$run/exit.png" ] && cp "$run/exit.png" "$leg_dir/exit.png"
    [ -s "$run/dmesg.txt" ] && cp "$run/dmesg.txt" "$leg_dir/dmesg.txt"
    [ -s "$profile/sample-profile.txt" ] && cp "$profile/sample-profile.txt" "$leg_dir/sample-profile.txt"
    if [ -s "$run/freq-before.txt" ]; then
        cp "$run/freq-before.txt" "$leg_dir/freq-before.txt"
        cat "$policy/stats/time_in_state" >"$leg_dir/freq-after.txt" 2>/dev/null
    fi
    if [ "$status" != ok ]; then
        set +f
        for item in "$profile"/*crash* "$profile"/logs/*.log "$profile"/*.log; do
            [ -f "$item" ] && [ "$(wc -c <"$item")" -le 262144 ] && cp "$item" "$leg_dir/"
        done
        set -f
    fi
    printf 'spec=%s\nbinary=%s\nbinary_hash=%s\nsettings=%s\nargs=%s\nstatus=%s\n' \
        "$spec" "$binary" "$binary_hash" "$settings" "$*" "$status" >"$leg_dir/leg.txt"
    [ "$profile_at" = sd ] && rm -rf "$profile"
    rm -rf "$run"
    record
}

say "Session $session, $total legs, budget ${budget_s}s"
write_summary
screen blue 3 "DIAG TOTAL" "NO TOCAR NADA" "HASTA $(((budget_s + 59) / 60)) MIN"

broken_display=0
exec 4<"$session/plan.tsv"
while IFS="$TAB" read -r seq group tape spec <&4; do
    run_leg 4<&-
    if [ "$status" = unkillable ]; then
        broken_display=$((broken_display + 1))
        if [ "$broken_display" -ge 2 ]; then reason="two processes could not be stopped"; state=ABORTED; break; fi
    fi
done
exec 4<&-

if [ "$state" = RUNNING ]; then state=COMPLETE; reason=-; fi
say "Finished: $state ok=$done_ok failed=$done_bad skipped=$done_skip"
write_summary
if [ "$state" = COMPLETE ] && [ "$done_bad" = 0 ] && [ "$done_ok" -gt 0 ]; then
    screen green 20 "LISTO" "OK $done_ok  SALTADAS $done_skip" "VOLVIENDO AL MENU"
else
    screen red 20 "TERMINADO" "OK $done_ok  FALLOS $done_bad" "SALTADAS $done_skip"
fi
[ "$done_ok" -gt 0 ]
