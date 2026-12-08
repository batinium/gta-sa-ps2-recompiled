#!/bin/sh
# The merge gates in one run (docs/HELPERS.md "The gates"): before a commit / merge, or by hand.
#
#   sh tools/hooks/pre-merge-gates.sh              every gate, in parallel; one line each, the output of a failing one
#   sh tools/hooks/pre-merge-gates.sh --list       the gate names
#   SA_GATES_SKIP="unittest new_functions" sh tools/hooks/pre-merge-gates.sh      leave gates out
#   SA_GATES_ONLY="duplicates docs" sh tools/hooks/pre-merge-gates.sh             only these
#
# Installed as a git hook by `python3 tools/install_hooks.py <checkout>` (pre-commit and pre-merge-commit); a hook
# run checks the WORKING TREE of the checkout (not only the staged files). Skip once with `git commit --no-verify`.
# Exit 0 when every gate passed, 1 otherwise.

top=$(git rev-parse --show-toplevel 2>/dev/null) || { echo "pre-merge-gates: not in a git checkout"; exit 1; }
cd "$top" || exit 1
# a hook runs with GIT_DIR / GIT_INDEX_FILE set; the tools (and the unit tests' scratch trees) run git themselves
unset $(git rev-parse --local-env-vars) 2>/dev/null
PY=${PYTHON:-python3}
# the oldest Python at hand: macOS' own (3.9) is what a player's Mac runs start.sh and the launcher's builds with
OLDPY=${OLDPY:-/usr/bin/python3}
"$OLDPY" -c 'pass' >/dev/null 2>&1 || OLDPY=$PY

GATES="duplicates platform_rules docs offline_setup i18n unittest old_python env_switches new_functions shaders"
gate_cmd() {
    case "$1" in
        duplicates) echo "$PY tools/check_duplicates.py" ;;
        platform_rules) echo "env SA_DUPCHECK=0 $PY tools/check_platform_rules.py" ;;  # its duplicates part is the gate above
        docs) echo "$PY tools/check_docs.py" ;;
        offline_setup) echo "$PY tools/gen_offline_setup.py --check" ;;
        i18n) echo "$PY tools/i18n.py check" ;;
        unittest) echo "$PY -m unittest discover -s tests/tools -q" ;;
        # every tool must run on the oldest Python start.sh accepts, and the build's own tests pass on it
        old_python) echo "$OLDPY -I tools/py_compat_check.py && $OLDPY -m unittest discover -s tests/tools -p 'test_py_compat.py' -q" ;;
        env_switches) echo "$PY tools/env_switch_check.py" ;;
        new_functions) echo "$PY tools/new_function_check.py --quiet" ;;
        shaders) echo "$PY tools/shaderc.py --check --quiet" ;;  # docs/SHADERS.md; passes as "skipped" without compilers
    esac
}

if [ "$1" = "--list" ]; then
    for g in $GATES; do printf '%-15s %s\n' "$g" "$(gate_cmd "$g")"; done
    exit 0
fi
hook=""
[ "$1" = "--hook" ] && hook=" ($2 hook)"

want() {
    if [ -n "$SA_GATES_ONLY" ]; then
        case " $SA_GATES_ONLY " in *" $1 "*) ;; *) return 1 ;; esac
    fi
    case " $SA_GATES_SKIP " in *" $1 "*) return 1 ;; esac
    return 0
}

tmp=$(mktemp -d "${TMPDIR:-/tmp}/sa_gates.XXXXXX") || exit 1
trap 'rm -rf "$tmp"' EXIT INT TERM
start=$(date +%s)
echo "gates$hook: $(git rev-parse --abbrev-ref HEAD 2>/dev/null) in $top"
run=""
for g in $GATES; do
    if ! want "$g"; then
        echo "  skip  $g"
        continue
    fi
    run="$run $g"
    (
        s=$(date +%s)
        sh -c "$(gate_cmd "$g")" >"$tmp/$g.out" 2>&1
        echo "$? $(( $(date +%s) - s ))" >"$tmp/$g.rc"
    ) &
done
wait

failed=""
for g in $run; do
    read -r rc secs <"$tmp/$g.rc"
    last=$(grep -v '^[[:space:]]*$' "$tmp/$g.out" | tail -n 1 | cut -c1-110)
    if [ "$rc" = "0" ]; then
        printf '  ok    %-15s %3ss  %s\n' "$g" "$secs" "$last"
    else
        printf '  FAIL  %-15s %3ss  %s\n' "$g" "$secs" "$last"
        failed="$failed $g"
    fi
done
for g in $failed; do
    echo
    echo "---- $g: $(gate_cmd "$g") (last 40 lines) ----"
    tail -n 40 "$tmp/$g.out"
done
total=$(( $(date +%s) - start ))
if [ -n "$failed" ]; then
    echo
    echo "gates: FAILED:$failed (${total}s). Fix them; run one again with: SA_GATES_ONLY=\"<name>\" sh tools/hooks/pre-merge-gates.sh"
    [ -n "$hook" ] && echo "(a deliberate exception: git commit --no-verify, and say why in the report)"
    exit 1
fi
echo "gates: all passed (${total}s)"
exit 0
