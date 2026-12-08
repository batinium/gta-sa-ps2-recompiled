#!/usr/bin/env python3
"""Install the merge gates (tools/hooks/pre-merge-gates.sh) as git hooks of one checkout.

    python3 tools/install_hooks.py PATH                  pre-commit + pre-merge-commit hooks of the checkout at PATH
    python3 tools/install_hooks.py PATH --status         what is installed there
    python3 tools/install_hooks.py PATH --uninstall      remove them (a hook that was there before comes back)
    python3 tools/install_hooks.py PATH --worktree-local a linked worktree: hooks for THAT worktree only
    python3 tools/install_hooks.py PATH --shared         a linked worktree: into the common hooks folder anyway
    ... --hooks pre-commit                               only some hooks;  --dry-run: print, change nothing

The hook is a small wrapper: it runs tools/hooks/pre-merge-gates.sh of the checkout being committed (so a branch
always runs its own gates). A hook that already exists under the same name is kept as <name>.pre-sa-gates and runs
first. Linked worktrees share ONE hooks folder with the main checkout (git rev-parse --git-common-dir), so a plain
install there would change every checkout: the tool refuses, and offers
  --worktree-local  sets core.hooksPath for that worktree only (git config --worktree; needs
                    `git config extensions.worktreeConfig true` once, which the tool does not do for you) to a private
                    hooks folder in the worktree's git dir; every other hook of the common folder (pre-push ...) gets a
                    forwarding stub there, so the push rules keep running;
  --shared          the common folder (the main checkout and every worktree get the gates).
"""
import os
import stat
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402

MARK = "sa-gates"
BACKUP = ".pre-sa-gates"
DEFAULT_HOOKS = ("pre-commit", "pre-merge-commit")
LOCAL_DIR = "hooks-sa-gates"

WRAPPER = """#!/bin/sh
# {mark}: installed by tools/install_hooks.py; runs the merge gates of the checkout being committed
here=$(dirname "$0")
if [ -x "$here/{name}{backup}" ]; then
    "$here/{name}{backup}" "$@" || exit $?
fi
top=$(git rev-parse --show-toplevel) || exit 1
if [ ! -f "$top/tools/hooks/pre-merge-gates.sh" ]; then
    echo "{mark}: $top/tools/hooks/pre-merge-gates.sh not found (an older branch): gates skipped"
    exit 0
fi
exec sh "$top/tools/hooks/pre-merge-gates.sh" --hook {name}
"""

FORWARD = """#!/bin/sh
# {mark}: forwards to the common hook (this worktree's core.hooksPath points at its own folder)
exec "{target}" "$@"
"""


def git(path, *args):
    r = subprocess.run(["git", "-C", path] + list(args), capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("git %s failed in %s: %s" % (" ".join(args), path, r.stderr.strip()))
    return r.stdout.strip()


def git_opt(path, *args):
    r = subprocess.run(["git", "-C", path] + list(args), capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def absdir(path, p):
    return os.path.normpath(p if os.path.isabs(p) else os.path.join(path, p))


def layout(path):
    """-> dict: top, git_dir, common_dir, hooks (where git runs hooks from now), linked, local_hooks_path"""
    top = git(path, "rev-parse", "--show-toplevel")
    gd = absdir(top, git(top, "rev-parse", "--git-dir"))
    cd = absdir(top, git(top, "rev-parse", "--git-common-dir"))
    return {"top": top, "git_dir": gd, "common_dir": cd, "hooks": absdir(top, git(top, "rev-parse", "--git-path", "hooks")),
            "linked": os.path.realpath(gd) != os.path.realpath(cd),
            "worktree_hooks_path": git_opt(top, "config", "--worktree", "--get", "core.hooksPath")}


def is_ours(p):
    try:
        with open(p, encoding="utf-8", errors="replace") as f:
            return MARK in f.read(400)
    except OSError:
        return False


def write_exec(p, text, dry):
    print(("would write " if dry else "wrote ") + p)
    if dry:
        return
    with open(p, "w", encoding="utf-8") as f:
        f.write(text)
    os.chmod(p, os.stat(p).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def install_into(hooks_dir, names, dry):
    if not dry:
        os.makedirs(hooks_dir, exist_ok=True)
    for name in names:
        p = os.path.join(hooks_dir, name)
        if os.path.exists(p) and not is_ours(p):
            print(("would keep " if dry else "kept ") + "the existing %s as %s%s (it runs first)" % (name, name, BACKUP))
            if not dry:
                os.replace(p, p + BACKUP)
        write_exec(p, WRAPPER.format(mark=MARK, name=name, backup=BACKUP), dry)


def uninstall_from(hooks_dir, names, dry):
    for name in names:
        p = os.path.join(hooks_dir, name)
        if is_ours(p):
            print(("would remove " if dry else "removed ") + p)
            if not dry:
                os.remove(p)
                if os.path.exists(p + BACKUP):
                    os.replace(p + BACKUP, p)
                    print("restored the earlier %s" % name)


def common_hooks(L):
    """the hooks folder of the common git dir (the main checkout's .git/hooks unless core.hooksPath is set globally)"""
    hp = git_opt(L["top"], "config", "--get", "core.hooksPath")
    if hp and hp != L["worktree_hooks_path"]:
        return absdir(L["top"], os.path.expanduser(hp))
    return os.path.join(L["common_dir"], "hooks")


def status(L, names):
    print("checkout: %s%s" % (L["top"], " (linked worktree)" if L["linked"] else ""))
    print("git runs hooks from: %s%s" % (L["hooks"], " (core.hooksPath of this worktree)" if L["worktree_hooks_path"] else ""))
    for name in names:
        p = os.path.join(L["hooks"], name)
        what = "gates installed" if is_ours(p) else ("another hook" if os.path.exists(p) else "none")
        print("  %-17s %s%s" % (name, what, " (+ the earlier hook, run first)" if os.path.exists(p + BACKUP) else ""))
    return 0


def main(argv=None):
    ap = cliargs.parser(__doc__,
                        ("path", "a checkout or linked worktree"),
                        ("--hooks", {"default": ",".join(DEFAULT_HOOKS), "help": "comma list (default %(default)s)"}),
                        ("--worktree-local", {"action": "store_true"}),
                        ("--shared", {"action": "store_true"}),
                        ("--uninstall", {"action": "store_true"}),
                        ("--status", {"action": "store_true"}),
                        ("--dry-run", {"action": "store_true"}))
    a = ap.parse_args(argv)
    names = [n for n in a.hooks.split(",") if n]
    L = layout(os.path.abspath(a.path))
    if a.status:
        return status(L, names)
    local_dir = os.path.join(L["git_dir"], LOCAL_DIR)
    if a.uninstall:
        uninstall_from(L["hooks"], names, a.dry_run)
        if L["worktree_hooks_path"] and absdir(L["top"], L["worktree_hooks_path"]) == local_dir:
            print(("would unset" if a.dry_run else "unset") + " core.hooksPath of this worktree (back to the common hooks)")
            if not a.dry_run:
                git(L["top"], "config", "--worktree", "--unset", "core.hooksPath")
        return 0
    if L["linked"] and not (a.worktree_local or a.shared) and not L["worktree_hooks_path"]:
        print("%s is a linked worktree: its hooks folder %s is shared with the main checkout and every other worktree.\n"
              "  --worktree-local  hooks for this worktree only (core.hooksPath via git config --worktree)\n"
              "  --shared          install into the shared folder anyway" % (L["top"], L["hooks"]))
        return 2
    if a.worktree_local:
        if not L["linked"]:
            print("--worktree-local is for a linked worktree; %s is a main checkout (install without it)" % L["top"])
            return 2
        if git_opt(L["top"], "config", "--get", "extensions.worktreeConfig").lower() != "true":
            print("per-worktree config is off in this repository. Turn it on once (affects nothing else):\n"
                  "  git -C %s config extensions.worktreeConfig true\nthen run this again." % L["top"])
            return 2
        common = common_hooks(L)
        if not a.dry_run:
            os.makedirs(local_dir, exist_ok=True)
        # every other hook of the common folder keeps running (the push rules live in pre-push)
        if os.path.isdir(common):
            for h in sorted(os.listdir(common)):
                src = os.path.join(common, h)
                if h.endswith(".sample") or h.endswith(BACKUP) or h in names or not os.access(src, os.X_OK) or \
                        not os.path.isfile(src):
                    continue
                write_exec(os.path.join(local_dir, h), FORWARD.format(mark=MARK, target=src), a.dry_run)
            for h in names:  # a common hook of the same name runs first
                src = os.path.join(common, h)
                if os.path.isfile(src) and os.access(src, os.X_OK) and not is_ours(src):
                    write_exec(os.path.join(local_dir, h + BACKUP), FORWARD.format(mark=MARK, target=src), a.dry_run)
        install_into(local_dir, names, a.dry_run)
        print(("would set" if a.dry_run else "set") + " core.hooksPath of this worktree to " + local_dir)
        if not a.dry_run:
            git(L["top"], "config", "--worktree", "core.hooksPath", local_dir)
        return 0
    install_into(L["hooks"], names, a.dry_run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
