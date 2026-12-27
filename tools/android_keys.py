#!/usr/bin/env python3
"""The Android release key (docs/RELEASING.md "Android"): made, found, checked and backed up without typing a password.

    python3 tools/android.py keygen --auto [--json]     a new key with a random password (secrets), kept in the system's
                                                        credential store; prints where, and the certificate's SHA-256
    python3 tools/android.py key-status [--json]        is there a key, which certificate, is its password readable
    python3 tools/android.py key-backup --to DIR [--with-password] [--json]
                                                        copy the key (and a note on how to get its password) to DIR

The key lives outside every repository: `~/.config/gta-sa-recompiled/release.jks` (macOS, Linux), `%APPDATA%\\gta-sa-recompiled`
(Windows); SA_KEY_HOME replaces that folder (tests, a second key). Its password is kept in

    macOS    the login Keychain (`security`, service "gta-sa-recompiled-release")
    Linux    the Secret Service (`secret-tool`), when installed
    Windows  a DPAPI-encrypted file next to the key (PowerShell; bound to the user account; not tried on a real PC yet)
    else     a 0600 file `release.pass` next to the key (as readable as the key itself: it only keeps the password out of
             the shell history, `ps` and the repository)

keytool reads the passwords from environment variables (its "env" option), never on a command line, and the build hands
them to Gradle's own environment only. Nothing here runs unless asked: `build --release` never creates a key.
"""
import contextlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import games  # noqa: E402
import app_ids  # noqa: E402  whose key this is: folder, alias, the names in the environment

SERVICE = app_ids.KEY_FOLDER + "-release"
DEFAULT_ALIAS = app_ids.KEY_ALIAS
ENV_STORE, ENV_PASS, ENV_ALIAS = app_ids.KEY_ENV  # the environment names of a key the caller brings


def service():
    """The credential store's item name; a key in a custom SA_KEY_HOME (tests, a second key) gets an item of its own."""
    if os.environ.get("SA_KEY_HOME"):
        import hashlib
        return SERVICE + "-" + hashlib.sha1(key_home().encode()).hexdigest()[:8]
    return SERVICE


class KeyError_(Exception):
    """A problem with a plain-words message (not a crash)."""


def key_home():
    if os.environ.get("SA_KEY_HOME"):
        return os.path.abspath(os.path.expanduser(os.environ["SA_KEY_HOME"]))
    if os.name == "nt":
        return os.path.join(os.environ.get("APPDATA") or os.path.expanduser("~"), app_ids.KEY_FOLDER)
    return os.path.join(os.path.expanduser("~"), ".config", app_ids.KEY_FOLDER)


def default_keystore():
    return os.path.join(key_home(), "release.jks")


def inside_a_repository(path):
    """True when `path` is inside this source folder or any folder that has a .git above it."""
    path = os.path.abspath(path)
    with contextlib.suppress(ValueError):
        if os.path.commonpath([path, ROOT]) == ROOT:
            return True
    d = path if os.path.isdir(path) else os.path.dirname(path)
    while True:
        if os.path.exists(os.path.join(d, ".git")):
            return True
        parent = os.path.dirname(d)
        if parent == d:
            return False
        d = parent


def keytool():
    exe = "keytool" + (".exe" if os.name == "nt" else "")
    if os.environ.get("JAVA_HOME") and os.path.isfile(os.path.join(os.environ["JAVA_HOME"], "bin", exe)):
        return os.path.join(os.environ["JAVA_HOME"], "bin", exe)
    found = shutil.which("keytool")
    if not found:
        raise KeyError_("keytool was not found: it is part of the Java JDK (17 or newer). The launcher's Mobile page, or "
                        "`" + games.android_command("setup") + "`, installs one.")
    return found


@contextlib.contextmanager
def private_files():
    """Files created inside are readable by this user only."""
    old = os.umask(0o077)
    try:
        yield
    finally:
        os.umask(old)


def _run_keytool(args, **env):
    e = dict(os.environ)
    e.update(env)
    return subprocess.run([keytool()] + args, capture_output=True, text=True, env=e)


# ---- where the password is kept ------------------------------------------------------------------------------------------

def _info_path(ks):
    return os.path.splitext(ks)[0] + ".json"


def _file_path(ks):
    return os.path.splitext(ks)[0] + ".pass"


def _ps(script, **env):
    e = dict(os.environ)
    e.update(env)
    return subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script], capture_output=True, text=True, env=e)


def store_password(ks, alias, password):
    """Keeps the password; returns the name of the store used."""
    if os.environ.get("SA_KEY_STORE") == "file":  # tests / a machine without a credential store
        pass
    elif sys.platform == "darwin" and shutil.which("security"):
        # `security -i` reads its commands from stdin: the password is not on a command line (ps)
        cmd = 'add-generic-password -U -a "%s" -s "%s" -w "%s"\n' % (alias, service(), password)
        r = subprocess.run(["security", "-i"], input=cmd, capture_output=True, text=True)
        if r.returncode == 0 and "error" not in (r.stderr + r.stdout).lower():
            return "keychain"
    elif sys.platform.startswith("linux") and shutil.which("secret-tool"):
        r = subprocess.run(["secret-tool", "store", "--label=%s release key" % app_ids.APP_NAME, "service", service(),
                            "account", alias], input=password, capture_output=True, text=True)
        if r.returncode == 0:
            return "secret-service"
    elif os.name == "nt":
        r = _ps("[Console]::Out.Write((ConvertTo-SecureString $env:SA_KEY_PW -AsPlainText -Force | ConvertFrom-SecureString))",
                SA_KEY_PW=password)
        if r.returncode == 0 and r.stdout.strip():
            with open(_file_path(ks) + ".dpapi", "w", encoding="ascii") as f:
                f.write(r.stdout.strip())
            return "dpapi"
    with private_files(), open(_file_path(ks), "w", encoding="utf-8") as f:
        f.write(password + "\n")
    with contextlib.suppress(OSError):
        os.chmod(_file_path(ks), 0o600)
    return "file"


def read_password(ks, alias, store):
    """The stored password, or None."""
    try:
        if store == "keychain":
            r = subprocess.run(["security", "find-generic-password", "-a", alias, "-s", service(), "-w"], capture_output=True, text=True)
            return r.stdout.rstrip("\n") if r.returncode == 0 else None
        if store == "secret-service":
            r = subprocess.run(["secret-tool", "lookup", "service", service(), "account", alias], capture_output=True, text=True)
            return r.stdout.rstrip("\n") if r.returncode == 0 and r.stdout else None
        if store == "dpapi":
            with open(_file_path(ks) + ".dpapi", encoding="ascii") as f:
                blob = f.read().strip()
            r = _ps("$s = ConvertTo-SecureString $env:SA_KEY_BLOB; "
                    "[Console]::Out.Write([Runtime.InteropServices.Marshal]::PtrToStringAuto("
                    "[Runtime.InteropServices.Marshal]::SecureStringToBSTR($s)))", SA_KEY_BLOB=blob)
            return r.stdout if r.returncode == 0 and r.stdout else None
        with open(_file_path(ks), encoding="utf-8") as f:
            return f.read().rstrip("\n")
    except OSError:
        return None


def password_hint(ks, alias, store):
    """How a person gets the password back, without it."""
    return {
        "keychain": 'macOS Keychain, item "%s", account "%s" (Keychain Access, or: security find-generic-password -a %s -s %s -w)'
                    % (service(), alias, alias, service()),
        "secret-service": "the Secret Service (secret-tool lookup service %s account %s)" % (service(), alias),
        "dpapi": "%s.dpapi, readable only by this Windows user (PowerShell ConvertTo-SecureString)" % _file_path(ks),
        "file": "the file %s (readable by this user only)" % _file_path(ks),
    }.get(store, "unknown")


# ---- the key -----------------------------------------------------------------------------------------------------------

def fingerprint(ks, password, alias):
    r = _run_keytool(["-list", "-v", "-keystore", ks, "-storepass:env", "SA_KS_PW", "-alias", alias], SA_KS_PW=password)
    if r.returncode != 0:
        raise KeyError_("keytool could not read the key (%s)" % (r.stderr or r.stdout).strip().splitlines()[-1:])
    m = re.search(r"SHA-?256:\s*([0-9A-Fa-f:]{95})", r.stdout)
    return m.group(1).upper() if m else ""


def read_info(ks):
    try:
        with open(_info_path(ks), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def keygen_auto(path=None, alias=None):
    """A key with a random password at `path` (default the user's release.jks), refusing to overwrite or to go in a repo."""
    ks = os.path.abspath(os.path.expanduser(path or default_keystore()))
    alias = alias or os.environ.get(ENV_ALIAS) or DEFAULT_ALIAS
    if inside_a_repository(ks):
        raise KeyError_("the key must live outside every repository (%s is inside one)" % ks)
    if os.path.exists(ks):
        raise KeyError_("%s exists already: keep it (a new key cannot update an app signed with the old one), or choose "
                        "another --keystore" % ks)
    password = secrets.token_urlsafe(24)
    with private_files():
        os.makedirs(os.path.dirname(ks), exist_ok=True)
        r = _run_keytool(["-genkeypair", "-keystore", ks, "-alias", alias, "-keyalg", "RSA", "-keysize", "4096",
                          "-validity", "10000", "-dname", "CN=%s, O=%s" % (app_ids.APP_NAME, app_ids.KEY_OWNER),
                          "-storetype", "PKCS12", "-storepass:env", "SA_KS_PW", "-keypass:env", "SA_KS_PW"], SA_KS_PW=password)
    if r.returncode != 0 or not os.path.isfile(ks):
        raise KeyError_("keytool failed: " + ((r.stderr or r.stdout).strip().splitlines() or ["?"])[-1])
    with contextlib.suppress(OSError):
        os.chmod(ks, 0o600)
    try:
        store = store_password(ks, alias, password)
        fp = fingerprint(ks, password, alias)
    except BaseException:
        os.remove(ks)  # never leave a key whose password was lost
        raise
    info = {"alias": alias, "password_store": store, "fingerprint_sha256": fp, "created": int(time.time())}
    with private_files(), open(_info_path(ks), "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)
    return status(ks)


def status(path=None):
    ks = os.path.abspath(os.path.expanduser(path or os.environ.get(ENV_STORE) or default_keystore()))
    info = read_info(ks)
    alias = info.get("alias") or os.environ.get(ENV_ALIAS) or DEFAULT_ALIAS
    out = {"keystore": ks, "exists": os.path.isfile(ks), "alias": alias, "password_store": info.get("password_store", ""),
           "password_available": False, "fingerprint_sha256": info.get("fingerprint_sha256", ""),
           "created": info.get("created"), "inside_repository": inside_a_repository(ks),
           "backup_hint": "Copy the key to a USB stick or a cloud drive you trust: " + games.android_command("key-backup --to DIR") +
                          ". A lost key means nobody can update the app: everybody must uninstall it first (their saves go)."}
    if out["exists"]:
        pw = os.environ.get(ENV_PASS) if os.environ.get(ENV_STORE) else None
        pw = pw or (read_password(ks, alias, info["password_store"]) if info.get("password_store") else None)
        out["password_available"] = bool(pw)
        if pw and not out["fingerprint_sha256"]:
            with contextlib.suppress(KeyError_):
                out["fingerprint_sha256"] = fingerprint(ks, pw, alias)
    return out


def credentials(allow_missing=False):
    """{SA_KEYSTORE, SA_KEYSTORE_PASS, SA_KEY_ALIAS[, SA_KEY_PASS]} for Gradle: SA_KEYSTORE from the environment (with its
    SA_KEYSTORE_PASS), else the stored default key. Raises KeyError_ (what to do) when there is none; creates nothing."""
    env_ks = os.environ.get(ENV_STORE)
    if env_ks:
        ks = os.path.abspath(os.path.expanduser(env_ks))
        if not os.path.isfile(ks):
            raise KeyError_("%s=%s is not a file" % (ENV_STORE, ks))
        info = read_info(ks)
        alias = os.environ.get(ENV_ALIAS) or info.get("alias") or DEFAULT_ALIAS
        pw = os.environ.get(ENV_PASS) or (read_password(ks, alias, info["password_store"]) if info.get("password_store") else None)
        if not pw:
            raise KeyError_("%s is set but %s is not (and no stored password was found for it)" % (ENV_STORE, ENV_PASS))
    else:
        ks = default_keystore()
        if not os.path.isfile(ks):
            raise KeyError_("there is no release key yet (%s). Make one once: %s  - "
                            "or sign with this machine's debug key for a try-out: add --allow-debug-key" % (ks, games.android_command("keygen --auto")))
        info = read_info(ks)
        alias = os.environ.get(ENV_ALIAS) or info.get("alias") or DEFAULT_ALIAS
        pw = read_password(ks, alias, info.get("password_store", "file"))
        if not pw:
            raise KeyError_("the release key %s is there but its password could not be read (stored in: %s). Set %s, "
                            "or restore the password's store" % (ks, password_hint(ks, alias, info.get("password_store", "file")), ENV_PASS))
    env = {ENV_STORE: ks, ENV_PASS: pw, ENV_ALIAS: alias}
    if os.environ.get("SA_KEY_PASS"):
        env["SA_KEY_PASS"] = os.environ["SA_KEY_PASS"]
    return env


def gradle_credentials():
    """Map the selected game's stored key to the Android project's signing variables."""
    key = credentials()
    out = dict(zip(("SA_KEYSTORE", "SA_KEYSTORE_PASS", "SA_KEY_ALIAS"), (key[ENV_STORE], key[ENV_PASS], key[ENV_ALIAS])))
    if "SA_KEY_PASS" in key:
        out["SA_KEY_PASS"] = key["SA_KEY_PASS"]
    return out


def backup(to, with_password=False):
    """Copies the key, its info and a note on where the password is into `to` (never a repository)."""
    to = os.path.abspath(os.path.expanduser(to))
    if inside_a_repository(to):
        raise KeyError_("%s is inside a repository: a backup of the key must not be" % to)
    st = status()
    if not st["exists"]:
        raise KeyError_("there is no key to back up (%s)" % st["keystore"])
    os.makedirs(to, exist_ok=True)
    copied = []
    with private_files():
        for src in (st["keystore"], _info_path(st["keystore"])):
            if os.path.isfile(src):
                dst = os.path.join(to, os.path.basename(src))
                shutil.copy2(src, dst)
                copied.append(dst)
        note = os.path.join(to, "release-key-README.txt")
        with open(note, "w", encoding="utf-8") as f:
            f.write(app_ids.APP_NAME + " release key (the app's identity: every update must be signed with it).\n"
                    "alias: %s\ncertificate SHA-256: %s\nthe password is kept in: %s\n"
                    % (st["alias"], st["fingerprint_sha256"], password_hint(st["keystore"], st["alias"], st["password_store"])))
            if with_password:
                f.write("The password is in release.password next to this note: keep the two files apart from the key.\n")
        copied.append(note)
        if with_password:
            pw = read_password(st["keystore"], st["alias"], st["password_store"])
            if not pw:
                raise KeyError_("the password could not be read, so it was not exported")
            pwf = os.path.join(to, "release.password")
            with open(pwf, "w", encoding="utf-8") as f:
                f.write(pw + "\n")
            copied.append(pwf)
    for p in copied:
        with contextlib.suppress(OSError):
            os.chmod(p, 0o600)
    return {"backup_dir": to, "files": copied, "password_exported": bool(with_password)}
